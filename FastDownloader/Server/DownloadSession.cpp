#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <stdio.h>
#include <string.h>
#include "DownloadSession.h"

DownloadSession::DownloadSession() : FdNetFSM(SESSION_FSM, FD_MBX_ID, 1, 2, 4) {
	file = NULL;
	cntBytesSent = 0;
	SetDefaultFSMData();
}

DownloadSession::~DownloadSession() {
	CloseFile();
}

// Resets the data of the current transfer
void DownloadSession::SetDefaultFSMData() {
	segOffset = segLength = segSent = 0;
	segStartTick = 0;
}

void DownloadSession::NoFreeInstances() {
	printf("[server] NoFreeInstances()\n");
}

// Registers the event handlers for each state and configures the tick timer
void DownloadSession::Initialize() {
	SetState(FSM_IDLE);
	SetDefaultFSMData();

	InitEventProc(FSM_IDLE, MSG_GET_INFO, (PROC_FUN_PTR)&DownloadSession::Idle_GetInfo);
	InitEventProc(FSM_IDLE, MSG_GET_SEGMENT, (PROC_FUN_PTR)&DownloadSession::Idle_GetSegment);
	InitEventProc(FSM_IDLE, MSG_CONN_LOST, (PROC_FUN_PTR)&DownloadSession::Idle_ConnLost);
	InitEventProc(FSM_SENDING, TIMER_TICK_EXPIRED, (PROC_FUN_PTR)&DownloadSession::Sending_Tick);
	InitEventProc(FSM_SENDING, MSG_CONN_LOST, (PROC_FUN_PTR)&DownloadSession::Sending_ConnLost);
	InitUnexpectedEventProc(FSM_IDLE, (PROC_FUN_PTR)&DownloadSession::Unexpected);
	InitUnexpectedEventProc(FSM_SENDING, (PROC_FUN_PTR)&DownloadSession::Unexpected);

	InitTimerBlock(TIMER_TICK_ID, T_TICK_COUNT, TIMER_TICK_EXPIRED);
}

// Accepts the connection and marks this instance as connected
int DownloadSession::acceptConnection(SOCKET newSocket, void* exParam) {
	int r = NetFSM::acceptConnection(newSocket, exParam);
	if (r == 0) {
		connected = true;
		printf("[server %u] connection accepted\n", GetObjectId());
	}
	return r;
}

// Builds the full path of a requested file inside the server root directory
bool DownloadSession::BuildPath(const char* name, char* path, uint32 pathSize) {
	// Reject names that could escape the root directory (path traversal)
	if (strchr(name, '\\') || strchr(name, '/') || strchr(name, ':') || strstr(name, ".."))
		return false;
	if (strlen(SERVER_ROOT_DIR) + strlen(name) + 1 > pathSize)
		return false;
	strcpy(path, SERVER_ROOT_DIR);
	strcat(path, name);
	return true;
}

// Gets the file size, returns false if the file cannot be read
bool DownloadSession::QueryFileSize(const char* path, uint32& size) {
	FILE* f = fopen(path, "rb");
	if (f == NULL) return false;
	fseek(f, 0, SEEK_END);
	long s = ftell(f);
	fclose(f);
	if (s < 0) return false;
	size = (uint32)s;
	return true;
}

// Sends MSG_ERROR with the given error code to the worker
void DownloadSession::SendError(uint32 code) {
	NetBegin(MSG_ERROR);
	AddParamDWord(P_ERR_CODE, code);
	NetEnd(WORKER_FSM);
}

void DownloadSession::CloseFile() {
	if (file != NULL) {
		fclose(file);
		file = NULL;
	}
}

// Cleans up after a disconnect and returns the instance to the free pool
void DownloadSession::ReleaseInstance() {
	if (!connected) return;
	connected = false;
	CloseFile();
	StopTimerIfRunning(TIMER_TICK_ID);
	SetDefaultFSMData();
	SetState(FSM_IDLE);
	FreeFSM();
}

// Handles GET_INFO: replies with the file size or an error
void DownloadSession::Idle_GetInfo() {
	char name[128], path[256];
	uint32 size = 0;

	bool exists = GetStringParam(P_FILE_NAME, name, sizeof(name))
		&& BuildPath(name, path, sizeof(path))
		&& QueryFileSize(path, size);
	if (!exists) {
		printf("[server %u] GET_INFO: non-existent file\n", GetObjectId());
		SendError(ERR_NOT_FOUND);
		return;
	}
	NetBegin(MSG_FILE_INFO);
	AddParamDWord(P_FILE_SIZE, size);
	NetEnd(WORKER_FSM);
	printf("[server %u] GET_INFO: %s = %u B\n", GetObjectId(), name, size);
}

// Handles GET_SEGMENT: validates the request, opens the file and starts sending
void DownloadSession::Idle_GetSegment() {
	char name[128], path[256];
	DWORD offset = 0, length = 0;
	uint32 size = 0;

	if (!GetStringParam(P_FILE_NAME, name, sizeof(name)) || !BuildPath(name, path, sizeof(path)) ||
		!QueryFileSize(path, size)) {
		SendError(ERR_NOT_FOUND);
		return;
	}
	if (!GetParamDWord(P_OFFSET, offset) || !GetParamDWord(P_LENGTH, length) ||
		length == 0 || (unsigned long long)offset + length > size) {
		SendError(ERR_BAD_RANGE);
		return;
	}
	file = fopen(path, "rb");
	if (file == NULL || fseek(file, (long)offset, SEEK_SET) != 0) {
		CloseFile();
		SendError(ERR_IO);
		return;
	}
	segOffset = offset;
	segLength = length;
	segSent = 0;
	segStartTick = GetTickCount();
	StartTimer(TIMER_TICK_ID);
	SetState(FSM_SENDING);
	printf("[server %u] GET_SEGMENT: %s [%u, +%u]\n", GetObjectId(), name, offset, length);
}

// Runs on every tick and sends as much data as the rate limit currently allows
void DownloadSession::Sending_Tick() {
	DWORD elapsed = GetTickCount() - segStartTick;
	// Number of bytes that may have been sent since the segment started
	uint32 allowed = (uint32)((unsigned long long)SERVER_RATE_BPS * elapsed / 1000);
	uint32 n = (allowed > segSent) ? (allowed - segSent) : 0;
	uint32 remaining = segLength - segSent;

	while (allowed > segSent && remaining > 0) {
		uint32 n = allowed - segSent;

		if (n > CHUNK_MAX)
			n = CHUNK_MAX;

		if (n > remaining)
			n = remaining;

		// Temporary buffer for one DATA message
		uint8 buf[CHUNK_MAX];

		if (fread(buf, 1, n, file) != n) {
			SendError(ERR_IO);
			CloseFile();
			SetState(FSM_IDLE);
			return;
		}

		NetBegin(MSG_DATA);
		AddParamDWord(P_OFFSET, segOffset + segSent);
		AddParam(P_DATA, n, buf);

		// Sending failed: exit without restarting the timer
		if (!NetEnd(WORKER_FSM)) {
			return;
		}

		segSent += n;
		cntBytesSent += n;
		remaining -= n;
	}

	// Segment complete: notify the worker, otherwise wait for the next tick
	if (segSent >= segLength) {
		NetBegin(MSG_SEGMENT_DONE);
		NetEnd(WORKER_FSM);
		CloseFile();
		SetState(FSM_IDLE);
		printf("[server %u] segment sent\n", GetObjectId());
	}
	else {
		RestartTimer(TIMER_TICK_ID);
	}
}

// The client disconnected during a transfer
void DownloadSession::Sending_ConnLost() {
	printf("[server %u] connection lost during sending\n", GetObjectId());
	ReleaseInstance();
}

// The client closed the connection while the session was idle
void DownloadSession::Idle_ConnLost() {
	ReleaseInstance();
}

// Logs messages that are not expected in the current state
void DownloadSession::Unexpected() {
	printf("[server %u] unexpected message in state %u\n", GetObjectId(), GetState());
}

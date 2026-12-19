#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <stdio.h>
#include <string.h>
#include "DownloadSession.h"

DownloadSession::DownloadSession(): FdNetFSM(SESSION_FSM, FD_MBX_ID, 1, 2, 4) {
	file = NULL;
	cntBytesSent = 0;
	SetDefaultFSMData();
}

DownloadSession::~DownloadSession() {
	CloseFile();
}

void DownloadSession::SetDefaultFSMData() {
	segOffset = segLength = segSent = 0;
	segStartTick = 0;
}

void DownloadSession::NoFreeInstances() {
	printf("[server] NoFreeInstances()\n");
}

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

int DownloadSession::acceptConnection(SOCKET newSocket, void* exParam) {
	int r = NetFSM::acceptConnection(newSocket, exParam);
	if (r == 0) {
		connected = true;
		printf("[server %u] connection accepted\n", GetObjectId());
	}
	return r;
}

bool DownloadSession::BuildPath(const char* name, char* path, uint32 pathSize) {
	if (strchr(name, '\\') || strchr(name, '/') || strchr(name, ':') || strstr(name, ".."))
		return false;
	if (strlen(SERVER_ROOT_DIR) + strlen(name) + 1 > pathSize)
		return false;
	strcpy(path, SERVER_ROOT_DIR);
	strcat(path, name);
	return true;
}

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

void DownloadSession::ReleaseInstance() {
	if (!connected) return;
	connected = false;
	CloseFile();
	StopTimerIfRunning(TIMER_TICK_ID);
	SetDefaultFSMData();
	SetState(FSM_IDLE);
	FreeFSM();
}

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

void DownloadSession::Sending_Tick() {
	DWORD elapsed = GetTickCount() - segStartTick;
	uint32 allowed = (uint32)((unsigned long long)SERVER_RATE_BPS * elapsed / 1000);
	uint32 n = (allowed > segSent) ? (allowed - segSent) : 0;
	uint32 remaining = segLength - segSent;

	while (allowed > segSent && remaining > 0) {
		uint32 n = allowed - segSent;

		if (n > CHUNK_MAX)
			n = CHUNK_MAX;

		if (n > remaining)
			n = remaining;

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

		if (!NetEnd(WORKER_FSM)) {
			return;
		}

		segSent += n;
		cntBytesSent += n;
		remaining -= n;
	}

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

void DownloadSession::Sending_ConnLost() {
	printf("[server %u] connection lost during sending\n", GetObjectId());
	ReleaseInstance();
}

void DownloadSession::Idle_ConnLost() {
	ReleaseInstance();
}

void DownloadSession::Unexpected() {
	printf("[server %u] unexpected message in state %u\n", GetObjectId(), GetState());
}

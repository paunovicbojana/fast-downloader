#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <stdio.h>
#include <string.h>
#include "SegmentWorker.h"

SegmentWorker::SegmentWorker() : FdNetFSM(WORKER_FSM, FD_MBX_ID, 2, 3, 6) {
	ip[0] = fileName[0] = outPath[0] = 0;
	port = 0;
	part = NULL;
	cntDataReceived = 0;
	SetDefaultFSMData();
}

SegmentWorker::~SegmentWorker() {
	ClosePart();
}

// Copies the connection and file settings, keeping all strings null-terminated
void SegmentWorker::Configure(const char* serverIp, uint16 serverPort, const char* file, const char* out) {
	strncpy(ip, serverIp, sizeof(ip) - 1);       ip[sizeof(ip) - 1] = 0;
	strncpy(fileName, file, sizeof(fileName) - 1); fileName[sizeof(fileName) - 1] = 0;
	strncpy(outPath, out, sizeof(outPath) - 1);    outPath[sizeof(outPath) - 1] = 0;
	port = serverPort;
}

void SegmentWorker::SetDefaultFSMData() {
	reqOffset = reqLength = got = 0;
}

// Registers the event handlers for each state and configures the timers
void SegmentWorker::Initialize() {
	SetState(FSM_IDLE);
	SetDefaultFSMData();

	InitEventProc(FSM_IDLE, MSG_START_INFO, (PROC_FUN_PTR)&SegmentWorker::Idle_StartInfo);
	InitEventProc(FSM_IDLE, MSG_START_SEGMENT, (PROC_FUN_PTR)&SegmentWorker::Idle_StartSegment);

	InitEventProc(FSM_WAIT_INFO, MSG_FILE_INFO, (PROC_FUN_PTR)&SegmentWorker::Wait_FileInfo);
	InitEventProc(FSM_WAIT_INFO, MSG_ERROR, (PROC_FUN_PTR)&SegmentWorker::Wait_Error);
	InitEventProc(FSM_WAIT_INFO, TIMER_RESP_EXPIRED, (PROC_FUN_PTR)&SegmentWorker::Wait_TimerResp);

	InitEventProc(FSM_RECEIVING, MSG_DATA, (PROC_FUN_PTR)&SegmentWorker::Rec_Data);
	InitEventProc(FSM_RECEIVING, MSG_SEGMENT_DONE, (PROC_FUN_PTR)&SegmentWorker::Rec_SegmentDone);
	InitEventProc(FSM_RECEIVING, MSG_ERROR, (PROC_FUN_PTR)&SegmentWorker::Rec_Error);
	InitEventProc(FSM_RECEIVING, TIMER_DATA_EXPIRED, (PROC_FUN_PTR)&SegmentWorker::Rec_TimerData);
	InitEventProc(FSM_RECEIVING, MSG_CONN_LOST, (PROC_FUN_PTR)&SegmentWorker::Rec_ConnLost);
	InitEventProc(FSM_RECEIVING, MSG_ABORT_SEGMENT, (PROC_FUN_PTR)&SegmentWorker::Rec_Abort);

	InitUnexpectedEventProc(FSM_IDLE, (PROC_FUN_PTR)&SegmentWorker::Unexpected);
	InitUnexpectedEventProc(FSM_WAIT_INFO, (PROC_FUN_PTR)&SegmentWorker::Unexpected);
	InitUnexpectedEventProc(FSM_RECEIVING, (PROC_FUN_PTR)&SegmentWorker::Unexpected);

	InitTimerBlock(TIMER_RESP_ID, T_RESP_COUNT, TIMER_RESP_EXPIRED);
	InitTimerBlock(TIMER_DATA_ID, T_DATA_COUNT, TIMER_DATA_EXPIRED);
}

// Reports a result to the manager, 'value' is the number of received bytes
// (SEGMENT_ERR) or the file size (INFO_OK), it is ignored for other codes
void SegmentWorker::ReplyManager(uint16 code, uint32 value) {
	PrepareNewMessage(StandardMessageCoding, code);
	if (code == MSG_SEGMENT_ERR)
		AddParamDWord(P_RECEIVED, value);
	else if (code == MSG_INFO_OK)
		AddParamDWord(P_FILE_SIZE, value);
	LocalEnd(MANAGER_FSM, 0);
}

// Closes the part file if it is open
void SegmentWorker::ClosePart() {
	if (part != NULL) {
		fclose(part);
		part = NULL;
	}
}

// Common error path: clean up and report how many bytes were received
void SegmentWorker::FailSegment() {
	StopTimerIfRunning(TIMER_DATA_ID);
	CloseConnection();
	ClosePart();
	ReplyManager(MSG_SEGMENT_ERR, got);
	SetState(FSM_IDLE);
}

// Connects to the server and requests the file info
void SegmentWorker::Idle_StartInfo() {
	if (!Connect(ip, port)) {
		printf("[worker %u] cannot connect to server\n", GetObjectId());
		ReplyManager(MSG_INFO_ERR);
		return;
	}
	NetBegin(MSG_GET_INFO);
	AddStringParam(P_FILE_NAME, fileName);
	if (!NetEnd(SESSION_FSM)) {
		CloseConnection();
		ReplyManager(MSG_INFO_ERR);
		return;
	}
	StartTimer(TIMER_RESP_ID);
	SetState(FSM_WAIT_INFO);
}

// Opens the part file, connects to the server and requests the given range
void SegmentWorker::Idle_StartSegment() {
	DWORD offset = 0, length = 0;
	BYTE  append = 0;
	GetParamDWord(P_OFFSET, offset);
	GetParamDWord(P_LENGTH, length);
	GetParamByte(P_APPEND, append);
	reqOffset = offset;
	reqLength = length;
	got = 0;

	// Each segment is written to its own file: <output>.part<worker ID>
	char partPath[300];
	sprintf(partPath, "%s.part%u", outPath, GetObjectId());
	ClosePart();
	part = fopen(partPath, append ? "ab" : "wb");
	if (part == NULL) {
		printf("[worker %u] cannot open %s\n", GetObjectId(), partPath);
		ReplyManager(MSG_SEGMENT_ERR, 0);
		return;
	}
	if (!Connect(ip, port)) {
		ClosePart();
		ReplyManager(MSG_SEGMENT_ERR, 0);
		return;
	}
	NetBegin(MSG_GET_SEGMENT);
	AddStringParam(P_FILE_NAME, fileName);
	AddParamDWord(P_OFFSET, reqOffset);
	AddParamDWord(P_LENGTH, reqLength);
	if (!NetEnd(SESSION_FSM)) {
		CloseConnection();
		ClosePart();
		ReplyManager(MSG_SEGMENT_ERR, 0);
		return;
	}
	StartTimer(TIMER_DATA_ID);
	SetState(FSM_RECEIVING);
	printf("[worker %u] GET_SEGMENT [%u, +%u]\n", GetObjectId(), reqOffset, reqLength);
}

// File info received: pass the file size to the manager
void SegmentWorker::Wait_FileInfo() {
	DWORD size = 0;
	GetParamDWord(P_FILE_SIZE, size);
	StopTimerIfRunning(TIMER_RESP_ID);
	CloseConnection();
	ReplyManager(MSG_INFO_OK, size);
	SetState(FSM_IDLE);
}

// The server returned an error for the info request
void SegmentWorker::Wait_Error() {
	StopTimerIfRunning(TIMER_RESP_ID);
	CloseConnection();
	ReplyManager(MSG_INFO_ERR);
	SetState(FSM_IDLE);
}

// No response to the info request within t_resp
void SegmentWorker::Wait_TimerResp() {
	CloseConnection();
	ReplyManager(MSG_INFO_ERR);
	SetState(FSM_IDLE);
}


// Validates a data chunk and appends it to the part file
void SegmentWorker::Rec_Data() {
	uint8* p = GetParam(P_DATA);
	DWORD off = 0;

	if (p == NULL || !GetParamDWord(P_OFFSET, off)) {
		FailSegment();
		return;
	}

	uint32 len = GetUint16(p + 2);

	// Chunks must arrive in order and must not exceed the requested range
	if (len == 0 || off != reqOffset + got || len > reqLength - got) {
		printf("[worker %u] unexpected DATA offset %u, len %u\n",
			GetObjectId(), off, len);
		FailSegment();
		return;
	}

	if (part == NULL) {
		printf("[worker %u] part file is NULL\n", GetObjectId());
		FailSegment();
		return;
	}

	size_t written = fwrite(p + 4, 1, len, part);

	if (written != len) {
		printf("[worker %u] fwrite failed: %u/%u bytes\n",
			GetObjectId(), (uint32)written, len);
		FailSegment();
		return;
	}

	got += len;
	cntDataReceived += len;

	// Data is still arriving, so restart t_data
	RestartTimer(TIMER_DATA_ID);
}


// The server finished sending, check that the whole range arrived
void SegmentWorker::Rec_SegmentDone() {
	StopTimerIfRunning(TIMER_DATA_ID);
	CloseConnection();
	ClosePart();
	if (got == reqLength) {
		printf("[worker %u] segment done (%u B)\n", GetObjectId(), got);
		ReplyManager(MSG_SEGMENT_OK);
	}
	else {
		ReplyManager(MSG_SEGMENT_ERR, got);
	}
	SetState(FSM_IDLE);
}

// The server reported an error during the transfer
void SegmentWorker::Rec_Error() {
	printf("[worker %u] server error\n", GetObjectId());
	FailSegment();
}

// No data received within t_data
void SegmentWorker::Rec_TimerData() {
	printf("[worker %u] t_data ran out\n", GetObjectId());
	FailSegment();
}

// The connection dropped during the transfer
void SegmentWorker::Rec_ConnLost() {
	printf("[worker %u] connection lost\n", GetObjectId());
	// The connection is already gone, so CloseConnection() must not close it again
	connected = false;
	FailSegment();
}

// The manager cancelled the download: clean up without replying
void SegmentWorker::Rec_Abort() {
	StopTimerIfRunning(TIMER_DATA_ID);
	CloseConnection();
	ClosePart();
	SetState(FSM_IDLE);
}

// Unexpected messages are silently ignored
void SegmentWorker::Unexpected() {}
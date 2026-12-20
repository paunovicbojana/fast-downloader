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

void SegmentWorker::Configure(const char* serverIp, uint16 serverPort, const char* file, const char* out) {
	strncpy(ip, serverIp, sizeof(ip) - 1);       ip[sizeof(ip) - 1] = 0;
	strncpy(fileName, file, sizeof(fileName) - 1); fileName[sizeof(fileName) - 1] = 0;
	strncpy(outPath, out, sizeof(outPath) - 1);    outPath[sizeof(outPath) - 1] = 0;
	port = serverPort;
}

void SegmentWorker::SetDefaultFSMData() {
	reqOffset = reqLength = got = 0;
}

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

void SegmentWorker::ReplyManager(uint16 code, uint32 value) {
	PrepareNewMessage(StandardMessageCoding, code);
	if (code == MSG_SEGMENT_ERR)
		AddParamDWord(P_RECEIVED, value);
	else if (code == MSG_INFO_OK)
		AddParamDWord(P_FILE_SIZE, value);
	LocalEnd(MANAGER_FSM, 0);
}

void SegmentWorker::ClosePart() {
	if (part != NULL) {
		fclose(part);
		part = NULL;
	}
}

void SegmentWorker::FailSegment() {
	StopTimerIfRunning(TIMER_DATA_ID);
	CloseConnection();
	ClosePart();
	ReplyManager(MSG_SEGMENT_ERR, got);
	SetState(FSM_IDLE);
}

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

void SegmentWorker::Idle_StartSegment() {
	DWORD offset = 0, length = 0;
	BYTE  append = 0;
	GetParamDWord(P_OFFSET, offset);
	GetParamDWord(P_LENGTH, length);
	GetParamByte(P_APPEND, append);
	reqOffset = offset;
	reqLength = length;
	got = 0;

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

void SegmentWorker::Wait_FileInfo() {
	DWORD size = 0;
	GetParamDWord(P_FILE_SIZE, size);
	StopTimerIfRunning(TIMER_RESP_ID);
	CloseConnection();
	ReplyManager(MSG_INFO_OK, size);
	SetState(FSM_IDLE);
}

void SegmentWorker::Wait_Error() {
	StopTimerIfRunning(TIMER_RESP_ID);
	CloseConnection();
	ReplyManager(MSG_INFO_ERR);
	SetState(FSM_IDLE);
}

void SegmentWorker::Wait_TimerResp() {
	CloseConnection();
	ReplyManager(MSG_INFO_ERR);
	SetState(FSM_IDLE);
}


void SegmentWorker::Rec_Data() {
	uint8* p = GetParam(P_DATA);
	DWORD off = 0;

	if (p == NULL || !GetParamDWord(P_OFFSET, off)) {
		FailSegment();
		return;
	}

	uint32 len = GetUint16(p + 2);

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

	RestartTimer(TIMER_DATA_ID);
}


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

void SegmentWorker::Rec_Error() {
	printf("[worker %u] server error\n", GetObjectId());
	FailSegment();
}

void SegmentWorker::Rec_TimerData() {
	printf("[worker %u] t_data ran out\n", GetObjectId());
	FailSegment();
}

void SegmentWorker::Rec_ConnLost() {
	printf("[worker %u] connection lost\n", GetObjectId());
	connected = false;
	FailSegment();
}

void SegmentWorker::Rec_Abort() {
	StopTimerIfRunning(TIMER_DATA_ID);
	CloseConnection();
	ClosePart();
	SetState(FSM_IDLE);
}

void SegmentWorker::Unexpected() {}
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <stdio.h>
#include <string.h>
#include "DownloadManager.h"

DownloadManager::DownloadManager() : FiniteStateMachine(MANAGER_FSM, FD_MBX_ID, 1, 3, 4) {
	fileName[0] = outPath[0] = 0;
	nConn = 0;
	doneEvent = NULL;
	resultOk = false;
	resultTimeMs = 0;
	SetDefaultFSMData();
}

DownloadManager::~DownloadManager() {}

// Returns the message coding object, only coding 0 (standard) is supported
MessageInterface* DownloadManager::GetMessageInterface(uint32 id) {
	if (id == 0) return &StandardMsgCoding;
	throw TErrorObject(__LINE__, __FILE__, 0x01010400);
}

void DownloadManager::SetDefaultHeader(uint8 infoCoding) {
	SetMsgInfoCoding(infoCoding);
	SetMessageFromData();
}

// Resets the download progress data
void DownloadManager::SetDefaultFSMData() {
	fileSize = nSeg = finished = startTick = 0;
	for (uint32 i = 0; i < MAX_CONN; i++) {
		segDone[i] = 0;
		segFinished[i] = false;
		retryCount[i] = 0;
	}
}

void DownloadManager::NoFreeInstances() {}

// Registers the event handlers for each state and configures the timer
void DownloadManager::Initialize() {
	SetState(FSM_IDLE);

	InitEventProc(FSM_IDLE, MSG_START_DOWNLOAD, (PROC_FUN_PTR)&DownloadManager::Idle_StartDownload);
	InitEventProc(FSM_WAIT_INFO, MSG_INFO_OK, (PROC_FUN_PTR)&DownloadManager::Wait_InfoOk);
	InitEventProc(FSM_WAIT_INFO, MSG_INFO_ERR, (PROC_FUN_PTR)&DownloadManager::Wait_InfoErr);
	InitEventProc(FSM_WAIT_INFO, TIMER_INFO_EXPIRED, (PROC_FUN_PTR)&DownloadManager::Wait_TimerInfo);
	InitEventProc(FSM_DOWNLOADING, MSG_SEGMENT_OK, (PROC_FUN_PTR)&DownloadManager::Dl_SegmentOk);
	InitEventProc(FSM_DOWNLOADING, MSG_SEGMENT_ERR, (PROC_FUN_PTR)&DownloadManager::Dl_SegmentErr);

	InitUnexpectedEventProc(FSM_IDLE, (PROC_FUN_PTR)&DownloadManager::Unexpected);
	InitUnexpectedEventProc(FSM_WAIT_INFO, (PROC_FUN_PTR)&DownloadManager::Unexpected);
	InitUnexpectedEventProc(FSM_DOWNLOADING, (PROC_FUN_PTR)&DownloadManager::Unexpected);

	InitTimerBlock(TIMER_INFO_ID, T_INFO_COUNT, TIMER_INFO_EXPIRED);
}

// Stores the download parameters and sends MSG_START_DOWNLOAD to the manager itself
// This way the download is started from within the FSM system
void DownloadManager::StartDownload(const char* file, uint32 connections, const char* outputPath, HANDLE doneEvt) {
	strncpy(fileName, file, sizeof(fileName) - 1);
	fileName[sizeof(fileName) - 1] = 0;
	strncpy(outPath, outputPath, sizeof(outPath) - 1);
	outPath[sizeof(outPath) - 1] = 0;
	nConn = connections;
	doneEvent = doneEvt;

	uint8* msg = GetBuffer(MSG_HEADER_LENGTH);
	SetMsgFromAutomate(MANAGER_FSM, msg);
	SetMsgFromGroup(INVALID_08, msg);
	SetMsgObjectNumberFrom(0, msg);
	SetMsgToAutomate(MANAGER_FSM, msg);
	SetMsgToGroup(INVALID_08, msg);
	SetMsgObjectNumberTo(0, msg);
	SetMsgInfoCoding(0, msg);
	SetMsgCode(MSG_START_DOWNLOAD, msg);
	SetMsgInfoLength(0, msg);
	SendMessage(FD_MBX_ID, msg);
}

// Sends a message without parameters to the worker with the given ID
void DownloadManager::SendToWorker(uint32 workerId, uint16 code) {
	PrepareNewMessage(0x00, code);
	SetMsgToAutomate(WORKER_FSM);
	SetMsgObjectNumberTo(workerId);
	SendMessage(FD_MBX_ID);
}

// Asks worker 'idx' to download the missing part of segment 'idx'
// 'append' is true on a retry, so already received data is kept
void DownloadManager::SendStartSegment(uint32 idx, bool append) {
	PrepareNewMessage(0x00, MSG_START_SEGMENT);
	AddParamDWord(P_OFFSET, seg[idx].offset + segDone[idx]);
	AddParamDWord(P_LENGTH, seg[idx].length - segDone[idx]);
	AddParamByte(P_APPEND, append ? 1 : 0);
	SetMsgToAutomate(WORKER_FSM);
	SetMsgObjectNumberTo(idx);
	SendMessage(FD_MBX_ID);
}

// Concatenates the part files into the output file and deletes them
// Returns false on failure
bool DownloadManager::AssembleFile() {
	FILE* out = fopen(outPath, "wb");
	if (out == NULL) return false;
	bool ok = true;
	static uint8 buf[4096];
	for (uint32 i = 0; i < nSeg && ok; i++) {
		char partPath[300];
		sprintf(partPath, "%s.part%u", outPath, i);
		FILE* in = fopen(partPath, "rb");
		if (in == NULL) { ok = false; break; }
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
			if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
		}
		fclose(in);
		remove(partPath);
	}
	fclose(out);
	return ok;
}

// Stores and prints the result, returns to IDLE and signals the main thread
void DownloadManager::Finish(bool ok) {
	resultOk = ok;
	if (ok) {
		double kbs = resultTimeMs ? (fileSize / 1024.0) / (resultTimeMs / 1000.0) : 0.0;
		printf("[manager] DOWNLOAD_OK: %u B, %u connections, %u ms, %.1f KB/s\n", fileSize, nSeg, resultTimeMs, kbs);

	}
	else {
		printf("[manager] DOWNLOAD_ERR\n");
	}
	SetState(FSM_IDLE);
	if (doneEvent != NULL) SetEvent(doneEvent);
}

// Validates the parameters and asks worker 0 to get the file size
void DownloadManager::Idle_StartDownload() {
	SetDefaultFSMData();
	bool paramsOk = fileName[0] != 0 && outPath[0] != 0 && nConn >= 1 && nConn <= MAX_CONN;
	if (!paramsOk) {
		Finish(false);
		return;
	}
	SendToWorker(0, MSG_START_INFO);
	StartTimer(TIMER_INFO_ID);
	SetState(FSM_WAIT_INFO);
}

// File size received: split the file and start all segments
void DownloadManager::Wait_InfoOk() {
	DWORD size = 0;
	GetParamDWord(P_FILE_SIZE, size);
	if (IsTimerRunning(TIMER_INFO_ID)) StopTimer(TIMER_INFO_ID);
	fileSize = size;

	// The number of segments can be smaller than nConn for very small files
	nSeg = SegmentPlanner::Split(fileSize, nConn, seg);
	startTick = GetTickCount();

	// Empty file: just create an empty output file
	if (nSeg == 0) {
		bool ok = AssembleFile();
		resultTimeMs = 0;
		Finish(ok);
		return;
	}
	for (uint32 i = 0; i < nSeg; i++)
		SendStartSegment(i, false);
	SetState(FSM_DOWNLOADING);
}

// The file info request failed
void DownloadManager::Wait_InfoErr() {
	if (IsTimerRunning(TIMER_INFO_ID)) StopTimer(TIMER_INFO_ID);
	Finish(false);
}

// No file info received within t_info
void DownloadManager::Wait_TimerInfo() {
	Finish(false);
}

// A worker finished its segment, when all are done, assemble the file
void DownloadManager::Dl_SegmentOk() {
	// The sender's object ID is equal to the segment index
	uint32 idx = GetMsgObjectNumberFrom();
	if (idx >= nSeg || segFinished[idx]) return;
	segFinished[idx] = true;
	segDone[idx] = seg[idx].length;
	finished++;

	if (finished < nSeg) return;

	DWORD transferMs = GetTickCount() - startTick;
	bool fileOk = AssembleFile();
	DWORD totalMs = GetTickCount() - startTick;
	printf("[manager] transfer %u ms, assemble %u ms\n", transferMs, totalMs - transferMs);
	resultTimeMs = transferMs;
	Finish(fileOk);
}

// A worker failed: retry from where it stopped, up to MAX_RETRY times
void DownloadManager::Dl_SegmentErr() {
	uint32 idx = GetMsgObjectNumberFrom();
	DWORD received = 0;
	GetParamDWord(P_RECEIVED, received);
	if (idx >= nSeg || segFinished[idx]) return;

	segDone[idx] += received;
	if (segDone[idx] > seg[idx].length) segDone[idx] = seg[idx].length;

	if (retryCount[idx] < MAX_RETRY) {
		retryCount[idx]++;
		printf("[manager] segment %u: retry number %u, continue from %u\n",
			idx, retryCount[idx], seg[idx].offset + segDone[idx]);
		SendStartSegment(idx, true);
	}
	// Retries exhausted: abort the other workers and fail the download
	else {
		for (uint32 i = 0; i < nSeg; i++)
			if (i != idx && !segFinished[i])
				SendToWorker(i, MSG_ABORT_SEGMENT);
		Finish(false);
	}
}

// Unexpected messages are silently ignored
void DownloadManager::Unexpected() {}
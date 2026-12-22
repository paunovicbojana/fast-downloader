#ifndef _DOWNLOAD_MANAGER_H_
#define _DOWNLOAD_MANAGER_H_

#include <fsm.h>
#include <fsmsystem.h>
#include "../Common/Constants.h"
#include "../Common/SegmentPlanner.h"
#include "../kernel/stdMsgpc16pl16.h"

// Client-side coordinator: gets the file size, splits the file into segments,
// assigns them to workers, handles retries and assembles the final file
class DownloadManager : public FiniteStateMachine {
public:
	// IDLE: not started.
	// WAIT_INFO: waiting for the file size
	// DOWNLOADING: segments in progress
	enum DownloadManagerStates { FSM_IDLE, FSM_WAIT_INFO, FSM_DOWNLOADING };

private:
	stdMsg_pc16_pl16 StandardMsgCoding;

	MessageInterface* GetMessageInterface(uint32 id);
	void  SetDefaultHeader(uint8 infoCoding);
	void  SetDefaultFSMData();
	void  NoFreeInstances();
	uint8 GetMbxId() { return FD_MBX_ID; }
	uint8 GetAutomate() { return MANAGER_FSM; }

	// Event handlers
	void Idle_StartDownload();
	void Wait_InfoOk();
	void Wait_InfoErr();
	void Wait_TimerInfo();
	void Dl_SegmentOk();
	void Dl_SegmentErr();
	void Unexpected();

	// Helper function
	void SendToWorker(uint32 workerId, uint16 code);
	void SendStartSegment(uint32 idx, bool append);
	bool AssembleFile();
	void Finish(bool ok);

	// Name of the requested file, output path, number of connections,
	// and the event that signals the main thread when the download ends
	char   fileName[128];
	char   outPath[260];
	uint32 nConn;
	HANDLE doneEvent;

	// File size, number of segments and per-segment bookkeeping
	uint32  fileSize;
	uint32  nSeg;
	Segment seg[MAX_CONN];
	// Bytes received so far for each segment
	uint32  segDone[MAX_CONN];
	// Whether each segment is complete
	bool    segFinished[MAX_CONN];
	// Number of retries made for each segment
	uint32  retryCount[MAX_CONN];
	// Number of completed segments
	uint32  finished;
	// Time when the segment transfer started
	DWORD   startTick;

	// Result of the download, read by the main thread
	volatile bool resultOk;
	volatile uint32 resultTimeMs;

public:
	DownloadManager();
	~DownloadManager();

	void Initialize();
	void StartDownload(const char* file, uint32 connections, const char* outputPath, HANDLE doneEvt);

	bool   Succeeded()   const { return resultOk; }
	uint32 TimeMs()      const { return resultTimeMs; }
	uint32 FileSize()    const { return fileSize; }
	uint8  TestGetState() { return GetState(); }
	uint32 TestSegments() const { return nSeg; }
};

#endif /* _DOWNLOAD_MANAGER_H_ */

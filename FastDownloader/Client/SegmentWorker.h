#ifndef _SEGMENT_WORKER_H_
#define _SEGMENT_WORKER_H_

#include "../Common/FdNetFSM.h"

// Client-side automaton: uses its own TCP connection to fetch either
// the file info or one segment, and reports the result to the manager
class SegmentWorker : public FdNetFSM {
public:
	// IDLE: no task
	// WAIT_INFO: waiting for file info
	// RECEIVING: receiving segment data
	enum SegmentWorkerStates { FSM_IDLE, FSM_WAIT_INFO, FSM_RECEIVING };

	SegmentWorker();
	~SegmentWorker();

	void Initialize();
	// Sets the server address, file name and output path before the download starts
	void Configure(const char* serverIp, uint16 serverPort, const char* fileName, const char* outPath);

private:
	DWORD writeTimeTotal = 0;
	uint8 GetAutomate() { return WORKER_FSM; }
	uint8 GetMbxId() { return FD_MBX_ID; }
	void  SetDefaultFSMData();
	void  NoFreeInstances() {}

	// Event handlers, named as <State>_<Event>
	void Idle_StartInfo();
	void Idle_StartSegment();

	void Wait_FileInfo();
	void Wait_Error();
	void Wait_TimerResp();

	void Rec_Data();
	void Rec_SegmentDone();
	void Rec_Error();
	void Rec_TimerData();
	void Rec_ConnLost();
	void Rec_Abort();

	void Unexpected();

	// Helper functions
	void ReplyManager(uint16 code, uint32 value = 0);
	void ClosePart();
	void FailSegment();

	// Server address, requested file and output path
	char   ip[16];
	uint16 port;
	char   fileName[128];
	char   outPath[260];

	// Current part file, requested range and number of bytes received for it
	FILE* part;
	uint32 reqOffset;
	uint32 reqLength;
	uint32 got;

	// Total number of bytes received by this worker
	volatile uint32 cntDataReceived;

public:
	uint8  TestGetState() { return GetState(); }
	uint32 DataReceived() const { return cntDataReceived; }
};

#endif /* _SEGMENT_WORKER_H_ */

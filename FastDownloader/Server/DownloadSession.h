#ifndef _DOWNLOAD_SESSION_H_
#define _DOWNLOAD_SESSION_H_

#include "../Common/FdNetFSM.h"

// Server-side automaton: serves one client connection
// It answers file info requests and sends file segments at a limited rate
class DownloadSession : public FdNetFSM {
public:
	// IDLE: waiting for a request
	// SENDING: transferring a segment
	enum DownloadSessionStates { FSM_IDLE, FSM_SENDING };

	DownloadSession();
	~DownloadSession();

	void Initialize();
	// Called when a new client connects and is assigned to this instance
	int  acceptConnection(SOCKET newSocket, void* exParam = 0);

private:
	uint8 GetAutomate() { return SESSION_FSM; }
	uint8 GetMbxId() { return FD_MBX_ID; }
	void  SetDefaultFSMData();
	void  NoFreeInstances();

	// Event handlers, named as <State>_<Event>
	void Idle_GetInfo();
	void Idle_GetSegment();
	void Idle_ConnLost();
	void Sending_Tick();
	void Sending_ConnLost();
	void Unexpected();

	// Helper functions
	bool BuildPath(const char* name, char* path, uint32 pathSize);
	bool QueryFileSize(const char* path, uint32& size);
	void SendError(uint32 code);
	void CloseFile();
	void ReleaseInstance();

	// File currently being sent
	FILE* file;
	// Start offset, length and number of bytes already sent for the current segment
	uint32 segOffset;
	uint32 segLength;
	uint32 segSent;
	// Time when sending started, used for rate limiting
	DWORD  segStartTick;

	// Total number of bytes sent by this instance
	volatile uint32 cntBytesSent;

public:
	uint8  TestGetState() { return GetState(); }
	uint32 TestGetObjectId() { return GetObjectId(); }
	uint32 BytesSent() const { return cntBytesSent; }
};

#endif /* _DOWNLOAD_SESSION_H_ */

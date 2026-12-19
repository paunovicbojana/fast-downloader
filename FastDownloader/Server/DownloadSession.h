#ifndef _DOWNLOAD_SESSION_H_
#define _DOWNLOAD_SESSION_H_

#include "../Common/FdNetFSM.h"

class DownloadSession : public FdNetFSM {
public:
	enum DownloadSessionStates { FSM_IDLE, FSM_SENDING };

	DownloadSession();
	~DownloadSession();

	void Initialize();
	int  acceptConnection(SOCKET newSocket, void* exParam = 0);

private:
	uint8 GetAutomate() { return SESSION_FSM; }
	uint8 GetMbxId() { return FD_MBX_ID; }
	void  SetDefaultFSMData();
	void  NoFreeInstances();

	void Idle_GetInfo();
	void Idle_GetSegment();
	void Idle_ConnLost();
	void Sending_Tick();
	void Sending_ConnLost();
	void Unexpected();

	bool BuildPath(const char* name, char* path, uint32 pathSize);
	bool QueryFileSize(const char* path, uint32& size);
	void SendError(uint32 code);
	void CloseFile();
	void ReleaseInstance();

	FILE* file;
	uint32 segOffset;
	uint32 segLength;
	uint32 segSent;
	DWORD  segStartTick;

	volatile uint32 cntBytesSent;

public:
	uint8  TestGetState() { return GetState(); }
	uint32 TestGetObjectId() { return GetObjectId(); }
	uint32 BytesSent() const { return cntBytesSent; }
};

#endif /* _DOWNLOAD_SESSION_H_ */

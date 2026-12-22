#include <stdio.h>
#include <conio.h>

#include "fsmsystem.h"
#include "logfile.h"
#include "DownloadSession.h"

// FSM system with TCP support, hosts the session automata
FSMSystemWithTCP sys(1, 1);

// Thread that creates the sessions, starts listening and runs the FSM system
DWORD WINAPI SystemThread(void* data) {
	static DownloadSession sessions[MAX_SESSIONS];

	// Message buffer pool: number of buffers and buffer size for each class
	const uint8 buffClassNo = 5;
	uint32 buffsCount[buffClassNo] = { 200, 200, 500, 1000, 1000 };
	uint32 buffsLength[buffClassNo] = { 128, 256, 512, 1024, 4096 };

	LogFile lf("server.log", "./log.ini");
	LogAutomateNew::SetLogInterface(&lf);

	printf("[*] Initializing system...\n");
	sys.InitKernel(buffClassNo, buffsCount, buffsLength, 1, Timer10ms);

	// Register the pool of sessions, each client connection uses one instance
	sys.Add(&sessions[0], SESSION_FSM, MAX_SESSIONS, true);
	for (uint32 i = 1; i < MAX_SESSIONS; i++)
		sys.Add(&sessions[i], SESSION_FSM);

	printf("[*] Listening on port %u, root dir '%s', rate %u B/s per connection\n", SERVER_PORT, SERVER_ROOT_DIR, SERVER_RATE_BPS);
	// Incoming connections are assigned to SESSION_FSM instances
	sys.InitTCPServer(SERVER_PORT, SESSION_FSM);

	printf("[*] Starting system...\n");
	sys.Start();
	return 0;
}

// Starts the server and runs it until Enter is pressed
int main(int argc, char** argv) {
	DWORD thread_id;
	HANDLE thread_handle = CreateThread(NULL, 0, SystemThread, NULL, 0, &thread_id);
	printf("\nPress Enter for exit...");
	getchar();

	printf("[*] Stopping system...\n");
	sys.StopSystem();
	CloseHandle(thread_handle);
	return 0;
}

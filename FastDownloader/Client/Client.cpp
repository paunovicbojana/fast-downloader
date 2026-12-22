#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fsmsystem.h"
#include "logfile.h"
#include "DownloadManager.h"
#include "SegmentWorker.h"

// FSM system with TCP support, hosts the manager and worker automata
FSMSystemWithTCP sys(2, 1);

// Settings taken from the command line, plus the objects shared with the FSM thread
static char   g_ip[16] = "127.0.0.1";
static uint16 g_port = SERVER_PORT;
static char   g_file[128] = "";
static char   g_out[260] = "";
static uint32 g_conn = 1;
static HANDLE g_done = NULL;
static DownloadManager* g_manager = NULL;

// Thread that creates the automata, initializes the kernel and runs the FSM system
DWORD WINAPI SystemThread(void* data) {
	static DownloadManager manager;
	static SegmentWorker   worker[MAX_CONN];
	g_manager = &manager;

	// Message buffer pool: number of buffers and buffer size for each class
	const uint8 buffClassNo = 5;
	uint32 buffsCount[buffClassNo] = { 200, 200, 500, 1000, 1000 };
	uint32 buffsLength[buffClassNo] = { 128, 256, 512, 1024, 4096 };

	LogFile lf("client.log", "./log.ini");
	LogAutomateNew::SetLogInterface(&lf);

	sys.InitKernel(buffClassNo, buffsCount, buffsLength, 1, Timer10ms);

	// Register one manager and g_conn workers
	sys.Add(&manager, MANAGER_FSM, 1);
	sys.Add(&worker[0], WORKER_FSM, g_conn);
	for (uint32 i = 1; i < g_conn; i++)
		sys.Add(&worker[i], WORKER_FSM);
	for (uint32 i = 0; i < g_conn; i++)
		worker[i].Configure(g_ip, g_port, g_file, g_out);

	// Post the start message, it is processed once the system is running
	manager.StartDownload(g_file, g_conn, g_out, g_done);

	sys.Start();
	return 0;
}

// Parses the arguments, starts the download and waits for it to finish
// Exit code: 0 = success, 1 = invalid arguments, 2 = download failed
int main(int argc, char** argv) {
	if (argc < 5) {
		printf("Usage: %s <ip> <port> <file_name> <workers_count> [output_file]\n", argv[0]);
		return 1;
	}
	strncpy(g_ip, argv[1], sizeof(g_ip) - 1);
	g_port = (uint16)atoi(argv[2]);
	strncpy(g_file, argv[3], sizeof(g_file) - 1);
	g_conn = (uint32)atoi(argv[4]);
	strncpy(g_out, argc > 5 ? argv[5] : argv[3], sizeof(g_out) - 1);

	if (g_conn < 1 || g_conn > MAX_CONN) {
		printf("Number of workers must be between 1 and %u\n", MAX_CONN);
		return 1;
	}

	g_done = CreateEvent(NULL, TRUE, FALSE, NULL);
	DWORD thread_id;
	HANDLE thread_handle = CreateThread(NULL, 0, SystemThread, NULL, 0, &thread_id);

	// Block until the manager signals that the download is over
	WaitForSingleObject(g_done, INFINITE);

	bool ok = g_manager->Succeeded();
	sys.StopSystem();
	Sleep(100);
	CloseHandle(thread_handle);
	CloseHandle(g_done);
	printf("\nPress Enter for exit...");
	getchar();
	return ok ? 0 : 2;
}

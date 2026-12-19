
#ifndef _FD_CONSTANTS_H_
#define _FD_CONSTANTS_H_

#include "../kernel/kernelTypes.h"

/* ---------------------------------------------------------------------------
 * The server and client are two separate processes, each with its own FSMSystem.
 * Therefore, automaton type indices can be reused between the server and client.
 * ------------------------------------------------------------------------- */

 // Mailbox
const uint8 FD_MBX_ID = 0x00;

// Automaton types
const uint8 SESSION_FSM = 0x00;   // server: DownloadSession
const uint8 MANAGER_FSM = 0x00;   // client: DownloadManager
const uint8 WORKER_FSM = 0x01;    // client: SegmentWorker

// Network messages (client <-> server)
const uint16 MSG_GET_INFO = 0x0010;
const uint16 MSG_FILE_INFO = 0x0011;
const uint16 MSG_GET_SEGMENT = 0x0012;
const uint16 MSG_DATA = 0x0013;
const uint16 MSG_SEGMENT_DONE = 0x0014;
const uint16 MSG_ERROR = 0x0015;

// Internal client messages (manager <-> worker, main -> manager)
const uint16 MSG_START_DOWNLOAD = 0x0020;   // USER -> MANAGER
const uint16 MSG_START_INFO = 0x0021;
const uint16 MSG_INFO_OK = 0x0022;
const uint16 MSG_INFO_ERR = 0x0023;
const uint16 MSG_START_SEGMENT = 0x0024;
const uint16 MSG_SEGMENT_OK = 0x0025;
const uint16 MSG_SEGMENT_ERR = 0x0026;
const uint16 MSG_ABORT_SEGMENT = 0x0027;

// System message: NetFSM::NetError() sends this message to the automaton itself when the connection is lost
const uint16 MSG_CONN_LOST = 0x0030;

// Timer expiration signals
const uint16 TIMER_TICK_EXPIRED = 0x0040;   // server:  t_tick
const uint16 TIMER_RESP_EXPIRED = 0x0041;   // worker:  t_resp
const uint16 TIMER_DATA_EXPIRED = 0x0042;   // worker:  t_data
const uint16 TIMER_INFO_EXPIRED = 0x0043;   // manager: t_info

// Timer IDs (valid within a single automaton, from 0 to numOfTimers - 1)
const uint16 TIMER_TICK_ID = 0;   // server
const uint16 TIMER_INFO_ID = 0;   // manager
const uint16 TIMER_RESP_ID = 0;   // worker
const uint16 TIMER_DATA_ID = 1;   // worker

// Message parameter IDs
const uint16 P_FILE_NAME = 1;
const uint16 P_FILE_SIZE = 2;
const uint16 P_OFFSET = 3;
const uint16 P_LENGTH = 4;
const uint16 P_DATA = 5;
const uint16 P_ERR_CODE = 6;
const uint16 P_RECEIVED = 7;   // SEGMENT_ERR: number of bytes received before the error
const uint16 P_APPEND = 8;     // START_SEGMENT: 1 = continue writing to the existing part file

// Error codes (P_ERR_CODE)
const uint32 ERR_NOT_FOUND = 1;
const uint32 ERR_BAD_RANGE = 2;
const uint32 ERR_IO = 3;

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
const uint16 SERVER_PORT = 5000;
#define      SERVER_ROOT_DIR  "files\\"     // directory containing files offered by the server

const uint32 SERVER_RATE_BPS = 20000;      // bandwidth limit per connection (bytes/s)
const uint16 CHUNK_MAX = 3072;              // maximum number of bytes in a single DATA message

// Timers are specified in ticks - each tick represents 10 ms
const uint32 T_TICK_COUNT = 1;       // 10 ms
const uint32 T_RESP_COUNT = 300;     // 3 s
const uint32 T_DATA_COUNT = 300;     // 3 s
const uint32 T_INFO_COUNT = 500;     // 5 s

const uint32 MAX_RETRY = 3;          // maximum number of attempts per segment
const uint32 MAX_CONN = 8;           // maximum number of client connections (workers)
const uint32 MAX_SESSIONS = 16;      // maximum number of simultaneous connections on the server

#endif /* _FD_CONSTANTS_H_ */

#ifndef _FD_NETFSM_H_
#define _FD_NETFSM_H_

#include <string.h>
#include <stdio.h>
#include "../kernel/NetException.h"
#include "../kernel/NetFSM.h"
#include "../kernel/stdMsgpc16pl16.h"
#include "Constants.h"

// Common base class for automata that communicate over TCP (server session and client worker)
// Wraps message framing, connection handling and a few helper functions
class FdNetFSM : public NetFSM {
protected:
	StandardMessage StandardMsgCoding;
	// True while the TCP connection is open
	volatile bool connected;
	// Set while we close the connection ourselves, so NetError() ignores it
	volatile bool closingByUs;

public:
	FdNetFSM(uint8 automateId, uint8 mbxId, uint16 numOfTimers, uint16 numOfStates, uint16 maxProcPerState)
		: NetFSM(automateId, mbxId, numOfTimers, numOfStates, maxProcPerState), connected(false), closingByUs(false) {
	}

	// Returns the message coding object, only coding 0 (standard) is supported
	MessageInterface* GetMessageInterface(uint32 id) {
		if (id == 0) return &StandardMsgCoding;
		throw TErrorObject(__LINE__, __FILE__, 0x01010400);
	}
	void SetDefaultHeader(uint8 infoCoding) {
		SetMsgInfoCoding(infoCoding);
		SetMessageFromData();
	}

	// Converts a received network message into the internal FSM message format
	// Returns the message code, or 0 if the message is too short
	uint16 convertNetToFSMMessage() {

		if (receivedMessageLength < MSG_HEADER_LENGTH) {
			printf("[ERROR] Invalid received message length: %u\n",
				receivedMessageLength);
			return 0;
		}

		// Skip the network header and copy the rest of the message
		uint32 len = (uint32)receivedMessageLength - MSG_HEADER_LENGTH;

		memcpy(fsmMessageR,
			protocolMessageR + MSG_HEADER_LENGTH,
			len);

		fsmMessageRLength = (uint16)len;

		return (uint16)GetUint16(
			(uint8*)(protocolMessageR + MSG_CODE)
		);
	}

	// Copies the outgoing FSM message into the network send buffer
	void convertFSMToNetMessage() {
		memcpy(protocolMessageS, fsmMessageS, fsmMessageSLength);
		sendMsgLength = fsmMessageSLength;
	}
	uint8 getProtocolInfoCoding() { return StandardMessageCoding; }

	// Size of the length prefix placed in front of every TCP message (2 bytes)
	uint32 getTPKTLen() { return 2; }

	// Reads the message length from the prefix (big-endian)
	uint32 getLenFromTPKT(unsigned char* buff, int oldMessage = 0) {
		return ((uint32)buff[0] << 8) | buff[1];
	}

	// Writes the message length into the prefix (big-endian)
	void setTPKT(uint16 sendMsgLen, unsigned char* place) {
		place[0] = (unsigned char)((sendMsgLen >> 8) & 0xFF);
		place[1] = (unsigned char)(sendMsgLen & 0xFF);
	}

	// Called when the connection fails: sends MSG_CONN_LOST to this same automaton
	void NetError() {
		// A disconnect that we initiated is not an error
		if (closingByUs) return;
		uint8* msg = GetBuffer(MSG_HEADER_LENGTH);
		SetMsgFromAutomate(GetAutomate(), msg);
		SetMsgFromGroup(INVALID_08, msg);
		SetMsgObjectNumberFrom(GetObjectId(), msg);
		SetMsgToAutomate(GetAutomate(), msg);
		SetMsgToGroup(INVALID_08, msg);
		SetMsgObjectNumberTo(GetObjectId(), msg);
		SetMsgInfoCoding(StandardMessageCoding, msg);
		SetMsgCode(MSG_CONN_LOST, msg);
		SetMsgInfoLength(0, msg);
		SendMessage(GetMbxId(), msg);
	}

	// Opens a TCP connection to the given address, returns true on success
	bool Connect(const char* ipAddr, uint16 portNo) {
		try {
			setIP((char*)ipAddr);
			setPort(portNo);
			establishConnection();
			connected = true;
			return true;
		}
		catch (...) {
			connected = false;
			return false;
		}
	}

	// Closes the connection, if it is open, without triggering MSG_CONN_LOST
	void CloseConnection() {
		if (!connected) return;
		connected = false;
		closingByUs = true;
		try { killConnection(); }
		catch (...) {}
		closingByUs = false;
	}

	// Starts building a new message with the given code
	void NetBegin(uint16 code) { PrepareNewMessage(StandardMessageCoding, code); }

	// Sends the prepared message over TCP to the peer's automaton of type 'toAutomate'
	// Returns false if sending fails
	bool NetEnd(uint8 toAutomate) {
		SetMsgToAutomate(toAutomate);
		SetMsgToGroup(INVALID_08);
		SetMsgObjectNumberTo(0);
		try { sendToTCP(); return true; }
		catch (...) { return false; }
	}

	// Sends the prepared message to a local automaton with the given type and object ID
	void LocalEnd(uint8 toAutomate, uint32 toId) {
		SetMsgToAutomate(toAutomate);
		SetMsgObjectNumberTo(toId);
		SendMessage(GetMbxId());
	}

	// Reads a string parameter into 'out' and null-terminates it
	// Returns false if the parameter is missing, empty, or does not fit
	bool GetStringParam(uint16 code, char* out, uint32 outSize) {
		uint8* p = GetParam(code);
		if (p == NULL) return false;
		// The parameter length is read at offset 2, the data starts at offset 4
		uint32 len = GetUint16(p + 2);
		if (len == 0 || len >= outSize) return false;
		memcpy(out, p + 4, len);
		out[len] = 0;
		return true;
	}
	// Adds a string parameter, including the terminating zero
	void AddStringParam(uint16 code, const char* s) {
		AddParam(code, (uint32)strlen(s) + 1, (uint8*)s);
	}

	// Stops the timer only if it is currently running
	void StopTimerIfRunning(uint16 id) { if (IsTimerRunning(id)) StopTimer(id); }
};

#endif /* _FD_NETFSM_H_ */

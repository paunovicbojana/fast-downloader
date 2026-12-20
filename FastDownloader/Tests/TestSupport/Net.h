#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <functional>
#include <thread>
#include <mutex>
#include <atomic>
#include <vector>
#include <string>
#include "Wire.h"
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif

namespace fdt {

inline void WsaInit() {
	static bool done = []() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); return true; }();
	(void)done;
}

inline bool WaitReadable(SOCKET s, int timeoutMs) {
	fd_set fds; FD_ZERO(&fds); FD_SET(s, &fds);
	timeval tv; tv.tv_sec = timeoutMs / 1000; tv.tv_usec = (timeoutMs % 1000) * 1000;
	return select(0, &fds, NULL, NULL, &tv) > 0;
}

inline bool RecvAll(SOCKET s, uint8* buf, int n, int timeoutMs) {
	int got = 0;
	DWORD start = GetTickCount();
	while (got < n) {
		int left = timeoutMs - (int)(GetTickCount() - start);
		if (left <= 0 || !WaitReadable(s, left)) return false;
		int r = recv(s, (char*)buf + got, n - got, 0);
		if (r <= 0) return false;
		got += r;
	}
	return true;
}

inline bool SendAll(SOCKET s, const uint8* p, int n) {
	int sent = 0;
	while (sent < n) {
		int r = send(s, (const char*)p + sent, n - sent, 0);
		if (r <= 0) return false;
		sent += r;
	}
	return true;
}

inline bool SendMsg(SOCKET s, const Msg& m) {
	std::vector<uint8> b = Encode(m);
	return SendAll(s, &b[0], (int)b.size());
}

inline bool RecvMsg(SOCKET s, Msg& m, int timeoutMs) {
	uint8 h[2];
	if (!RecvAll(s, h, 2, timeoutMs)) return false;
	int len = (h[0] << 8) | h[1];
	if (len <= 0) return false;
	std::vector<uint8> body(len);
	if (!RecvAll(s, &body[0], len, timeoutMs)) return false;
	return Decode(&body[0], body.size(), m);
}

inline SOCKET ConnectTo(const char* ip, uint16 port) {
	WsaInit();
	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET) return INVALID_SOCKET;
	sockaddr_in a; memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = inet_addr(ip);
	if (connect(s, (sockaddr*)&a, sizeof(a)) != 0) { closesocket(s); return INVALID_SOCKET; }
	return s;
}

inline void CloseGraceful(SOCKET s) { shutdown(s, SD_BOTH); closesocket(s); }

/* true ako druga strana zatvori vezu u zadatom roku (podatke koji stignu odbacuje) */
inline bool PeerClosedWithin(SOCKET s, int timeoutMs) {
	DWORD start = GetTickCount();
	for (;;) {
		int left = timeoutMs - (int)(GetTickCount() - start);
		if (left <= 0 || !WaitReadable(s, left)) return false;
		char tmp[512];
		int r = recv(s, tmp, sizeof(tmp), 0);
		if (r <= 0) return true;
	}
}

/* Port za lazni server: razlicit za svaki test da ne bi smetali TIME_WAIT ostaci. */
inline uint16 NextPortValue() {
	static std::atomic<int> n(0);
	return (uint16)(21000 + (GetCurrentProcessId() % 3000) + n.fetch_add(1));
}

/* Jedna veza ka laznom serveru. Handler sme da salje poruke, da zatvori vezu ili da je "zaglavi". */
struct Conn {
	SOCKET s;
	explicit Conn(SOCKET sock) : s(sock) {}
	bool Send(const Msg& m) { return s != INVALID_SOCKET && SendMsg(s, m); }
	void Close() { if (s != INVALID_SOCKET) { CloseGraceful(s); s = INVALID_SOCKET; } }
	bool WaitPeerClose(int ms) { return s != INVALID_SOCKET && PeerClosedWithin(s, ms); }
};

/* "Lazni" server: slusa na portu, svaku primljenu poruku zabelezi i prosledi handleru.
   Pravi Client.exe se povezuje na njega, a test odredjuje kako server odgovara (scenario). */
class FakeServer {
public:
	typedef std::function<void(Conn&, const Msg&)> Handler;

	explicit FakeServer(Handler h) : port_(NextPortValue()), handler_(h), stop_(false), listen_(INVALID_SOCKET) {
		WsaInit();
		listen_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		sockaddr_in a; memset(&a, 0, sizeof(a));
		a.sin_family = AF_INET; a.sin_port = htons(port_); a.sin_addr.s_addr = inet_addr("127.0.0.1");
		bind(listen_, (sockaddr*)&a, sizeof(a));
		listen(listen_, 16);
		acceptor_ = std::thread(&FakeServer::AcceptLoop, this);
	}
	~FakeServer() { Stop(); }

	uint16 Port() const { return port_; }

	void Stop() {
		if (stop_.exchange(true)) return;
		if (acceptor_.joinable()) acceptor_.join();
		std::vector<std::thread> ts;
		{ std::lock_guard<std::mutex> g(mu_); ts.swap(conns_); }
		for (size_t i = 0; i < ts.size(); i++) if (ts[i].joinable()) ts[i].join();
		if (listen_ != INVALID_SOCKET) { closesocket(listen_); listen_ = INVALID_SOCKET; }
	}

	std::vector<Msg> Requests() const { std::lock_guard<std::mutex> g(mu_); return requests_; }
	std::vector<Msg> RequestsOf(uint16 code) const {
		std::vector<Msg> r;
		std::lock_guard<std::mutex> g(mu_);
		for (size_t i = 0; i < requests_.size(); i++) if (requests_[i].code == code) r.push_back(requests_[i]);
		return r;
	}
	size_t Count(uint16 code) const { return RequestsOf(code).size(); }

private:
	void AcceptLoop() {
		while (!stop_) {
			if (!WaitReadable(listen_, 100)) continue;
			SOCKET c = accept(listen_, NULL, NULL);
			if (c == INVALID_SOCKET) continue;
			std::lock_guard<std::mutex> g(mu_);
			conns_.push_back(std::thread(&FakeServer::ConnLoop, this, c));
		}
	}
	void ConnLoop(SOCKET c) {
		Conn conn(c);
		while (!stop_ && conn.s != INVALID_SOCKET) {
			if (!WaitReadable(c, 100)) continue;
			Msg req;
			if (!RecvMsg(c, req, 2000)) break;               // veza zatvorena ili neispravna poruka
			{ std::lock_guard<std::mutex> g(mu_); requests_.push_back(req); }
			handler_(conn, req);
		}
		conn.Close();
	}

	uint16 port_;
	Handler handler_;
	std::atomic<bool> stop_;
	SOCKET listen_;
	std::thread acceptor_;
	mutable std::mutex mu_;
	std::vector<std::thread> conns_;
	std::vector<Msg> requests_;
};


inline uint16 NextPort() { return NextPortValue(); }

} // namespace fdt

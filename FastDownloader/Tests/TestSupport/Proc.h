#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include "Wire.h"

namespace fdt {

/* Folder u kome su Server.exe i Client.exe: isti kao folder ove test biblioteke (Debug\).
   Moze da se promeni promenljivom okruzenja FD_BIN_DIR. */
inline std::string BinDir() {
	char env[MAX_PATH];
	if (GetEnvironmentVariableA("FD_BIN_DIR", env, MAX_PATH) > 0) return env;
	HMODULE h = NULL;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                   (LPCSTR)&BinDir, &h);
	char path[MAX_PATH];
	GetModuleFileNameA(h, path, MAX_PATH);
	std::string p(path);
	size_t k = p.find_last_of("\\/");
	return k == std::string::npos ? std::string(".") : p.substr(0, k);
}

inline bool MakeDirs(const std::string& path) {
	for (size_t i = 0; i < path.size(); i++) {
		if (path[i] == '\\' || path[i] == '/') {
			std::string part = path.substr(0, i);
			if (!part.empty() && part.back() != ':') CreateDirectoryA(part.c_str(), NULL);
		}
	}
	CreateDirectoryA(path.c_str(), NULL);
	return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

/* svez, prazan radni folder za jedan test: %TEMP%\fdtests\<ime>_<vreme> */
inline std::string NewTestDir(const std::string& name) {
	char tmp[MAX_PATH];
	GetTempPathA(MAX_PATH, tmp);
	char suffix[32];
	sprintf(suffix, "_%lu", (unsigned long)GetTickCount());
	std::string dir = std::string(tmp) + "fdtests\\" + name + suffix;
	MakeDirs(dir);
	return dir;
}

inline bool WriteBytes(const std::string& path, const std::vector<uint8>& d) {
	FILE* f = fopen(path.c_str(), "wb");
	if (!f) return false;
	if (!d.empty()) fwrite(&d[0], 1, d.size(), f);
	fclose(f);
	return true;
}

inline bool ReadBytes(const std::string& path, std::vector<uint8>& d) {
	d.clear();
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return false;
	uint8 buf[4096]; size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) d.insert(d.end(), buf, buf + n);
	fclose(f);
	return true;
}

inline bool FileExists(const std::string& path) { return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

/* deterministicki sadrzaj: svaki bajt zavisi od pozicije, pa pogresan offset/redosled ne moze da prodje neprimeceno */
inline std::vector<uint8> MakeData(size_t n) {
	std::vector<uint8> d(n);
	for (size_t i = 0; i < n; i++) d[i] = (uint8)((i * 31 + (i >> 8) * 7 + 5) & 0xFF);
	return d;
}

/* Pokretanje pravog .exe fajla.
   stdinBlocks = true : stdin je cev ciji kraj za pisanje ostaje otvoren -> getchar() u main-u BLOKIRA (server radi)
   stdinBlocks = false: stdin je NUL -> getchar() odmah vraca EOF (klijent zavrsava sam i vraca exit kod) */
class Process {
public:
	Process() : h_(NULL), stdinW_(NULL) {}
	~Process() { Kill(); }

	bool Start(const std::string& exe, const std::string& args, const std::string& cwd,
	           bool stdinBlocks, const std::string& outFile) {
		SECURITY_ATTRIBUTES sa; sa.nLength = sizeof(sa); sa.lpSecurityDescriptor = NULL; sa.bInheritHandle = TRUE;

		HANDLE out = CreateFileA(outFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
		                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		HANDLE in = NULL;
		if (stdinBlocks) {
			HANDLE w = NULL;
			if (!CreatePipe(&in, &w, &sa, 0)) return false;
			SetHandleInformation(w, HANDLE_FLAG_INHERIT, 0);
			stdinW_ = w;
		}
		else {
			in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
		}

		STARTUPINFOA si; memset(&si, 0, sizeof(si));
		si.cb = sizeof(si);
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdInput = in; si.hStdOutput = out; si.hStdError = out;

		PROCESS_INFORMATION pi; memset(&pi, 0, sizeof(pi));
		std::string cmd = "\"" + exe + "\" " + args;
		std::vector<char> buf(cmd.begin(), cmd.end()); buf.push_back(0);
		BOOL ok = CreateProcessA(NULL, &buf[0], NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL,
		                         cwd.empty() ? NULL : cwd.c_str(), &si, &pi);
		CloseHandle(out);
		CloseHandle(in);
		if (!ok) return false;
		CloseHandle(pi.hThread);
		h_ = pi.hProcess;
		return true;
	}

	/* false = istekao timeout (proces jos radi) */
	bool Wait(DWORD timeoutMs, DWORD& exitCode) {
		if (h_ == NULL) return false;
		if (WaitForSingleObject(h_, timeoutMs) != WAIT_OBJECT_0) return false;
		GetExitCodeProcess(h_, &exitCode);
		return true;
	}
	bool Running() { DWORD c; return h_ != NULL && !Wait(0, c); }

	void Kill() {
		if (stdinW_) { CloseHandle(stdinW_); stdinW_ = NULL; }
		if (h_) {
			DWORD c;
			if (WaitForSingleObject(h_, 0) != WAIT_OBJECT_0) { TerminateProcess(h_, 1); WaitForSingleObject(h_, 2000); }
			GetExitCodeProcess(h_, &c);
			CloseHandle(h_); h_ = NULL;
		}
	}

private:
	HANDLE h_, stdinW_;
	Process(const Process&);
	Process& operator=(const Process&);
};

} // namespace fdt

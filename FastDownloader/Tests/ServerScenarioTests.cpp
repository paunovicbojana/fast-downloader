/* Scenario testovi SERVERA (po granama SDL dijagrama DownloadSession).
 *
 * Pokrece se PRAVI Server.exe, a umesto pravog klijenta test se ponasa kao "sirovi" klijent:
 * otvara TCP vezu i salje GET_INFO / GET_SEGMENT poruke istim formatom kao Client.exe,
 * pa proverava sta server vraca (FILE_INFO, DATA..., SEGMENT_DONE, ERROR) i koliko to traje.
 *
 * Pre pokretanja zatvori rucno pokrenut Server.exe (koristi se isti port, SERVER_PORT). */
#include "CppUnitTest.h"
#include "TestSupport/Net.h"
#include "TestSupport/Proc.h"
#include <thread>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace fdt;

namespace {

const size_t FILE_SIZE = 60000;          // test.bin na serveru

Process& Srv()                { static Process p;              return p; }
std::vector<uint8>& FileData(){ static std::vector<uint8> d = MakeData(FILE_SIZE); return d; }

struct SegResult {
	bool done, error, contiguous;
	uint32 errCode;
	size_t dataMsgs, maxChunk;
	DWORD ms;
	std::vector<uint8> bytes;
	SegResult() : done(false), error(false), contiguous(true), errCode(0), dataMsgs(0), maxChunk(0), ms(0) {}
};

/* GET_SEGMENT + prijem svih DATA poruka do SEGMENT_DONE (ili ERROR). Proverava da su offseti uzastopni. */
SegResult RequestSegment(SOCKET s, const std::string& name, uint32 off, uint32 len, int timeoutMs = 15000) {
	SegResult r;
	Msg req(MSG_GET_SEGMENT);
	req.Str(P_FILE_NAME, name).Dword(P_OFFSET, off).Dword(P_LENGTH, len);
	DWORD t0 = GetTickCount();
	SendMsg(s, req);

	uint32 expect = off;
	for (;;) {
		Msg m;
		if (!RecvMsg(s, m, timeoutMs)) break;
		if (m.code == MSG_DATA) {
			const Param* d = m.Find(P_DATA);
			if (d == NULL || m.DwordOr(P_OFFSET, 0xFFFFFFFF) != expect) { r.contiguous = false; break; }
			r.bytes.insert(r.bytes.end(), d->data.begin(), d->data.end());
			expect += (uint32)d->data.size();
			r.dataMsgs++;
			if (d->data.size() > r.maxChunk) r.maxChunk = d->data.size();
		}
		else if (m.code == MSG_SEGMENT_DONE) { r.done = true; break; }
		else if (m.code == MSG_ERROR) { r.error = true; r.errCode = m.DwordOr(P_ERR_CODE, 0); break; }
	}
	r.ms = GetTickCount() - t0;
	return r;
}

/* GET_INFO -> ocekuje FILE_INFO (vraca true i velicinu) */
bool RequestInfo(SOCKET s, const std::string& name, uint32& size, uint32& errCode, int timeoutMs = 5000) {
	SendMsg(s, Msg(MSG_GET_INFO).Str(P_FILE_NAME, name));
	Msg m;
	if (!RecvMsg(s, m, timeoutMs)) { errCode = 0xFFFFFFFF; return false; }
	if (m.code == MSG_FILE_INFO) { size = m.DwordOr(P_FILE_SIZE, 0); return true; }
	errCode = m.DwordOr(P_ERR_CODE, 0);
	return false;
}

std::vector<uint8> Slice(const std::vector<uint8>& d, size_t off, size_t len) {
	return std::vector<uint8>(d.begin() + off, d.begin() + off + len);
}

struct Sock {                                  // RAII: zatvara vezu na kraju
	SOCKET s;
	Sock() : s(ConnectTo("127.0.0.1", SERVER_PORT)) {}
	~Sock() { if (s != INVALID_SOCKET) closesocket(s); }
	bool ok() const { return s != INVALID_SOCKET; }
};

} // namespace

TEST_CLASS(ServerScenarioTests)
{
public:

	TEST_CLASS_INITIALIZE(StartServer)
	{
		std::string dir = NewTestDir("server");
		MakeDirs(dir + "\\files");
		Assert::IsTrue(WriteBytes(dir + "\\files\\test.bin", FileData()), L"ne mogu da napravim test.bin");

		// stdin je cev koja ostaje otvorena: getchar() u main-u servera blokira, pa server radi
		Assert::IsTrue(Srv().Start(BinDir() + "\\Server.exe", "", dir, true, dir + "\\server_console.txt"),
		               L"Server.exe se ne pokrece (proveri folder sa exe fajlovima ili promenljivu FD_BIN_DIR)");

		bool ready = false;
		for (int i = 0; i < 75 && !ready; i++) {                 // do ~15 s
			Assert::IsTrue(Srv().Running(), L"Server.exe se odmah ugasio");
			SOCKET s = ConnectTo("127.0.0.1", SERVER_PORT);
			if (s != INVALID_SOCKET) { CloseGraceful(s); ready = true; }
			else Sleep(200);
		}
		Assert::IsTrue(ready, L"server ne slusa na SERVER_PORT");
		Sleep(500);                                              // da server oslobodi probnu vezu
	}

	TEST_CLASS_CLEANUP(StopServer)
	{
		Srv().Kill();
	}

	/* ---- IDLE: GET_INFO ---- */

	// SDL Server: IDLE/GET_INFO, FILE_EXISTS=YES -> FILE_INFO
	TEST_METHOD(GetInfo_ExistingFile_ReturnsFileInfo)
	{
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		uint32 size = 0, err = 0;
		Assert::IsTrue(RequestInfo(c.s, "test.bin", size, err), L"ocekivan FILE_INFO");
		Assert::AreEqual((unsigned long)FILE_SIZE, (unsigned long)size, L"velicina fajla");
	}

	// SDL Server: FILE_EXISTS=NO -> ERROR(ERR_NOT_FOUND). Ista veza ostaje u IDLE i prima novi zahtev.
	TEST_METHOD(GetInfo_MissingFile_ReturnsNotFound_ThenConnectionStillUsable)
	{
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		uint32 size = 0, err = 0;
		Assert::IsFalse(RequestInfo(c.s, "nema_me.bin", size, err), L"ocekivan ERROR");
		Assert::AreEqual((unsigned long)ERR_NOT_FOUND, (unsigned long)err, L"kod greske ERR_NOT_FOUND");
		Assert::IsTrue(RequestInfo(c.s, "test.bin", size, err), L"posle greske veza mora da radi");
	}

	// Ime fajla sa putanjom se odbija (zastita od izlaska iz foldera sa fajlovima)
	TEST_METHOD(GetInfo_PathTraversal_IsRejected)
	{
		const char* names[] = { "..\\test.bin", "sub/test.bin", "C:\\Windows\\win.ini", "..\\..\\x" };
		for (int i = 0; i < 4; i++) {
			Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
			uint32 size = 0, err = 0;
			Assert::IsFalse(RequestInfo(c.s, names[i], size, err), L"ime sa putanjom mora da bude odbijeno");
			Assert::AreEqual((unsigned long)ERR_NOT_FOUND, (unsigned long)err, L"ERR_NOT_FOUND");
		}
	}

	/* ---- IDLE: GET_SEGMENT, SENDING ---- */

	// SDL Server: RANGE_VALID=YES -> OPEN_FILE_SEEK, SENDING; t_tick -> READ_CHUNK, DATA; SEGMENT_END=NO (vise puta);
	// SEGMENT_END=YES -> SEGMENT_DONE, CLOSE_FILE, IDLE
	TEST_METHOD(GetSegment_ValidRange_StreamsExactBytes_ThenSegmentDone)
	{
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		SegResult r = RequestSegment(c.s, "test.bin", 1000, 5000);

		Assert::IsTrue(r.done, L"ocekivan SEGMENT_DONE");
		Assert::IsTrue(r.contiguous, L"DATA offseti moraju biti uzastopni");
		Assert::IsTrue(r.maxChunk <= CHUNK_MAX, L"DATA poruka ne sme biti veca od CHUNK_MAX");
		Assert::IsTrue(r.dataMsgs >= 2, L"segment se salje u vise DATA poruka");
		Assert::AreEqual((size_t)5000, r.bytes.size(), L"ukupno poslato bajtova");
		Assert::IsTrue(r.bytes == Slice(FileData(), 1000, 5000), L"sadrzaj segmenta se ne poklapa sa fajlom");
	}

	// Poslednji segment fajla (offset + length == velicina)
	TEST_METHOD(GetSegment_LastBytesOfFile_AreSent)
	{
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		SegResult r = RequestSegment(c.s, "test.bin", (uint32)FILE_SIZE - 700, 700);
		Assert::IsTrue(r.done, L"ocekivan SEGMENT_DONE");
		Assert::IsTrue(r.bytes == Slice(FileData(), FILE_SIZE - 700, 700), L"sadrzaj poslednjih 700 B");
	}

	// SDL Server: RANGE_VALID=NO -> ERROR(ERR_BAD_RANGE): iza kraja fajla, nulta duzina, offset van fajla
	TEST_METHOD(GetSegment_InvalidRanges_ReturnBadRange)
	{
		struct { uint32 off, len; } bad[] = { { (uint32)FILE_SIZE - 10, 100 }, { 0, 0 }, { (uint32)FILE_SIZE + 5, 1 } };
		for (int i = 0; i < 3; i++) {
			Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
			SegResult r = RequestSegment(c.s, "test.bin", bad[i].off, bad[i].len);
			Assert::IsTrue(r.error, L"ocekivan ERROR");
			Assert::AreEqual((unsigned long)ERR_BAD_RANGE, (unsigned long)r.errCode, L"ERR_BAD_RANGE");
			Assert::AreEqual((size_t)0, r.dataMsgs, L"nijedan bajt ne sme da se posalje");
		}
	}

	TEST_METHOD(GetSegment_MissingFile_ReturnsNotFound)
	{
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		SegResult r = RequestSegment(c.s, "nema_me.bin", 0, 100);
		Assert::IsTrue(r.error, L"ocekivan ERROR");
		Assert::AreEqual((unsigned long)ERR_NOT_FOUND, (unsigned long)r.errCode, L"ERR_NOT_FOUND");
	}

	// Posle SEGMENT_DONE server je opet u IDLE: ista veza moze da trazi novi segment i info
	TEST_METHOD(AfterSegmentDone_SameConnectionAcceptsNewRequests)
	{
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		SegResult r1 = RequestSegment(c.s, "test.bin", 0, 800);
		Assert::IsTrue(r1.done, L"prvi segment");
		uint32 size = 0, err = 0;
		Assert::IsTrue(RequestInfo(c.s, "test.bin", size, err), L"GET_INFO posle SEGMENT_DONE");
		SegResult r2 = RequestSegment(c.s, "test.bin", 800, 800);
		Assert::IsTrue(r2.done, L"drugi segment na istoj vezi");
		Assert::IsTrue(r2.bytes == Slice(FileData(), 800, 800), L"sadrzaj drugog segmenta");
	}

	/* ---- ograniceno brzina po vezi (simulacija) ---- */

	// READ_CHUNK sme da posalje najvise SERVER_RATE_BPS * proteklo vreme: segment od 'rate/2' bajtova traje ~0.5 s
	TEST_METHOD(SendRate_IsLimitedPerConnection)
	{
		uint32 len = SERVER_RATE_BPS / 2;                       // ocekivano oko 500 ms
		Assert::IsTrue(len <= FILE_SIZE, L"test.bin je premali za ovu brzinu (povecaj FILE_SIZE)");
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		SegResult r = RequestSegment(c.s, "test.bin", 0, len);

		Assert::IsTrue(r.done, L"ocekivan SEGMENT_DONE");
		Assert::IsTrue(r.ms >= 400, L"segment je stigao prebrzo: ogranicenje brzine ne radi");
		Assert::IsTrue(r.ms <= 3000, L"segment je stigao presporo");
	}

	// Vise veza istovremeno: svaka ima SVOJE ogranicenje, pa 3 veze traju koliko jedna, a ne 3 puta duze
	TEST_METHOD(ParallelConnections_EachHasItsOwnLimit)
	{
		uint32 len = SERVER_RATE_BPS / 2;                       // ~500 ms po vezi
		const int N = 3;
		SegResult res[N];
		bool ok[N] = { false, false, false };
		DWORD t0 = GetTickCount();
		std::vector<std::thread> th;
		for (int i = 0; i < N; i++) {
			th.push_back(std::thread([&, i]() {
				Sock c;
				if (!c.ok()) return;
				ok[i] = true;
				res[i] = RequestSegment(c.s, "test.bin", (uint32)i * len, len);
			}));
		}
		for (size_t i = 0; i < th.size(); i++) th[i].join();
		DWORD total = GetTickCount() - t0;

		for (int i = 0; i < N; i++) {
			Assert::IsTrue(ok[i] && res[i].done, L"svaka veza mora da dobije ceo segment");
			Assert::IsTrue(res[i].bytes == Slice(FileData(), (size_t)i * len, len), L"sadrzaj segmenta po vezi");
		}
		Assert::IsTrue(total <= 2000, L"3 paralelne veze moraju da traju priblizno koliko jedna (nema serijalizacije)");
	}

	/* ---- prekid veze (CONN_LOST) ---- */

	// SDL Server: SENDING/CONN_LOST -> zatvori fajl, oslobodi instancu; IDLE/CONN_LOST.
	// Ako instance ne bi bile oslobodjene, posle MAX_SESSIONS prekinutih veza server vise ne bi prihvatao nove.
	TEST_METHOD(ConnectionDroppedMidTransfer_SessionIsReleased)
	{
		const int rounds = (int)MAX_SESSIONS + 4;
		for (int i = 0; i < rounds; i++) {
			Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
			SendMsg(c.s, Msg(MSG_GET_SEGMENT).Str(P_FILE_NAME, "test.bin").Dword(P_OFFSET, 0).Dword(P_LENGTH, 50000));
			Msg m;
			Assert::IsTrue(RecvMsg(c.s, m, 3000) && m.code == MSG_DATA,
			               L"server mora da pocne slanje (sesija nije oslobodjena posle prethodnog prekida?)");
			// Sock destruktor prekida vezu usred slanja
		}
		Sleep(500);
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		uint32 size = 0, err = 0;
		Assert::IsTrue(RequestInfo(c.s, "test.bin", size, err), L"server mora da radi i posle mnogo prekinutih veza");
	}

	// Veza se prekine bez ijedne poruke (IDLE/CONN_LOST), pa se sve ponovi vise puta
	TEST_METHOD(ConnectionClosedWhileIdle_SessionIsReleased)
	{
		for (int i = 0; i < (int)MAX_SESSIONS + 4; i++) {
			Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
			uint32 size = 0, err = 0;
			Assert::IsTrue(RequestInfo(c.s, "test.bin", size, err), L"GET_INFO");
		}
		Sleep(300);
		Sock c; Assert::IsTrue(c.ok(), L"veza nije prihvacena");
		uint32 size = 0, err = 0;
		Assert::IsTrue(RequestInfo(c.s, "test.bin", size, err), L"server mora da radi i dalje");
	}
};

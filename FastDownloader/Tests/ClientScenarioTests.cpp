/* Scenario testovi KLIJENTA (po MSC dijagramima i granama SDL-a).
 *
 * Pokrece se PRAVI Client.exe, a umesto pravog servera se podize "lazni" server (FakeServer)
 * koji u svakom testu odgovara tacno onako kako to scenario trazi (greska, tisina, prekid veze...).
 * Provera: izlazni kod Client.exe (0 = DOWNLOAD_OK, 2 = DOWNLOAD_ERR), sadrzaj izlaznog fajla,
 * i koje je poruke lazni server primio (npr. koliko puta je trazen segment i od kog offseta). */
#include "CppUnitTest.h"
#include "TestSupport/Net.h"
#include "TestSupport/Proc.h"
#include "SegmentPlanner.h"
#include <algorithm>
#include <utility>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using namespace fdt;

namespace {

struct ClientRun {
	bool   finished;
	DWORD  exitCode;
	DWORD  elapsedMs;
	std::string dir, outFile;
	ClientRun() : finished(false), exitCode((DWORD)-1), elapsedMs(0) {}
};

ClientRun RunClient(uint16 port, const std::string& fileName, unsigned conns,
                    const std::string& testName, DWORD timeoutMs = 40000) {
	ClientRun r;
	r.dir = NewTestDir(testName);
	r.outFile = r.dir + "\\out.bin";
	char args[256];
	sprintf(args, "127.0.0.1 %u %s %u out.bin", (unsigned)port, fileName.c_str(), conns);

	Process p;
	DWORD t0 = GetTickCount();
	Assert::IsTrue(p.Start(BinDir() + "\\Client.exe", args, r.dir, false, r.dir + "\\client_console.txt"),
	               L"Client.exe se ne pokrece (proveri folder sa exe fajlovima ili promenljivu FD_BIN_DIR)");
	r.finished = p.Wait(timeoutMs, r.exitCode);
	r.elapsedMs = GetTickCount() - t0;
	if (!r.finished) p.Kill();
	return r;
}

/* salje DATA poruke (po 400 B) za deo [off, off+len) ali najvise 'limit' bajtova; vraca koliko je poslato */
size_t StreamData(Conn& c, const std::vector<uint8>& data, uint32 off, uint32 len, size_t limit) {
	size_t sent = 0;
	while (sent < len && sent < limit) {
		size_t n = (std::min)((size_t)400, (std::min)((size_t)len - sent, limit - sent));
		Msg m(MSG_DATA);
		m.Dword(P_OFFSET, off + (uint32)sent).Bytes(P_DATA, &data[off + sent], n);
		if (!c.Send(m)) break;
		sent += n;
	}
	return sent;
}

/* "dobar" server: GET_INFO -> FILE_INFO / ERROR, GET_SEGMENT -> DATA..., SEGMENT_DONE / ERROR */
void ServeNormally(Conn& c, const Msg& r, const std::vector<uint8>& data) {
	if (r.code == MSG_GET_INFO) {
		if (r.GetStr(P_FILE_NAME) == "test.bin") c.Send(Msg(MSG_FILE_INFO).Dword(P_FILE_SIZE, (uint32)data.size()));
		else c.Send(Msg(MSG_ERROR).Dword(P_ERR_CODE, ERR_NOT_FOUND));
	}
	else if (r.code == MSG_GET_SEGMENT) {
		uint32 off = r.DwordOr(P_OFFSET, 0), len = r.DwordOr(P_LENGTH, 0);
		if (len == 0 || (unsigned long long)off + len > data.size()) {
			c.Send(Msg(MSG_ERROR).Dword(P_ERR_CODE, ERR_BAD_RANGE));
		}
		else {
			StreamData(c, data, off, len, len);
			c.Send(Msg(MSG_SEGMENT_DONE));
		}
	}
}

typedef std::pair<unsigned long, unsigned long> Range;      // (offset, length)

std::vector<Range> SegmentRequests(const FakeServer& s) {
	std::vector<Msg> reqs = s.RequestsOf(MSG_GET_SEGMENT);
	std::vector<Range> out;
	for (size_t i = 0; i < reqs.size(); i++)
		out.push_back(Range(reqs[i].DwordOr(P_OFFSET, 0), reqs[i].DwordOr(P_LENGTH, 0)));
	return out;
}

void AssertOutputEquals(const ClientRun& r, const std::vector<uint8>& expected) {
	std::vector<uint8> got;
	Assert::IsTrue(ReadBytes(r.outFile, got), L"izlazni fajl ne postoji");
	Assert::AreEqual((size_t)expected.size(), (size_t)got.size(), L"izlazni fajl ima pogresnu velicinu");
	Assert::IsTrue(got == expected, L"sadrzaj izlaznog fajla se razlikuje od originala");
}

} // namespace

TEST_CLASS(ClientScenarioTests)
{
public:

	/* ===== MSC 1: Uspesno preuzimanje ===== */

	// MSC 1 sa jednom vezom. SDL: Manager PARAMS_OK=YES, INFO_OK, ALL_DONE=YES, FILE_OK=YES;
	// Worker WAIT_INFO/FILE_INFO, RECEIVING/DATA/SEGMENT_DONE, BYTES_OK=YES
	TEST_METHOD(Msc1_Success_OneConnection)
	{
		std::vector<uint8> data = MakeData(5000);
		FakeServer srv([&](Conn& c, const Msg& r) { ServeNormally(c, r, data); });
		ClientRun r = RunClient(srv.Port(), "test.bin", 1, "msc1_one");

		Assert::IsTrue(r.finished, L"klijent nije zavrsio u roku");
		Assert::AreEqual((DWORD)0, r.exitCode, L"ocekivan DOWNLOAD_OK (exit 0)");
		Assert::AreEqual((size_t)1, srv.Count(MSG_GET_INFO), L"jedan GET_INFO");
		std::vector<Range> segs = SegmentRequests(srv);
		Assert::AreEqual((size_t)1, segs.size(), L"jedan GET_SEGMENT");
		Assert::IsTrue(segs[0] == Range(0, 5000), L"segment [0, 5000)");
		AssertOutputEquals(r, data);
	}

	// MSC 1 sa vise veza: segmenti moraju tacno da odgovaraju SegmentPlanner-u, bez rupa i preklapanja.
	// Velicina 10001 nije deljiva sa 4, pa prvi segment dobija jedan bajt vise.
	TEST_METHOD(Msc1_Success_FourConnections_SegmentsMatchPlan)
	{
		std::vector<uint8> data = MakeData(10001);
		FakeServer srv([&](Conn& c, const Msg& r) { ServeNormally(c, r, data); });
		ClientRun r = RunClient(srv.Port(), "test.bin", 4, "msc1_four");

		Assert::AreEqual((DWORD)0, r.exitCode, L"ocekivan DOWNLOAD_OK");
		Segment plan[8];
		uint32 n = SegmentPlanner::Split((uint32)data.size(), 4, plan);
		std::vector<Range> expected;
		for (uint32 i = 0; i < n; i++) expected.push_back(Range(plan[i].offset, plan[i].length));
		std::vector<Range> got = SegmentRequests(srv);
		std::sort(expected.begin(), expected.end());
		std::sort(got.begin(), got.end());
		Assert::IsTrue(got == expected, L"zatrazeni segmenti ne odgovaraju planu podele");
		AssertOutputEquals(r, data);
	}

	// Manje bajtova nego veza: 3 bajta, 8 veza -> samo 3 segmenta po 1 bajt
	TEST_METHOD(Msc1_Success_FewerBytesThanConnections)
	{
		std::vector<uint8> data = MakeData(3);
		FakeServer srv([&](Conn& c, const Msg& r) { ServeNormally(c, r, data); });
		ClientRun r = RunClient(srv.Port(), "test.bin", 8, "msc1_few");

		Assert::AreEqual((DWORD)0, r.exitCode, L"ocekivan DOWNLOAD_OK");
		Assert::AreEqual((size_t)3, srv.Count(MSG_GET_SEGMENT), L"samo 3 segmenta");
		AssertOutputEquals(r, data);
	}

	// Prazan fajl. SDL: Manager INFO_OK -> nema segmenata, odmah sklapanje i DOWNLOAD_OK
	TEST_METHOD(Sdl_Manager_EmptyFile_NoSegmentsRequested)
	{
		std::vector<uint8> data;
		FakeServer srv([&](Conn& c, const Msg& r) { ServeNormally(c, r, data); });
		ClientRun r = RunClient(srv.Port(), "test.bin", 4, "sdl_empty");

		Assert::AreEqual((DWORD)0, r.exitCode, L"ocekivan DOWNLOAD_OK");
		Assert::AreEqual((size_t)0, srv.Count(MSG_GET_SEGMENT), L"nema GET_SEGMENT za prazan fajl");
		AssertOutputEquals(r, data);
	}

	/* ===== MSC 2: Fajl ne postoji ===== */

	// SDL: Server FILE_EXISTS=NO -> ERROR; Worker WAIT_INFO/ERROR -> INFO_ERR; Manager INFO_ERR -> DOWNLOAD_ERR
	TEST_METHOD(Msc2_FileNotFound_DownloadFails)
	{
		std::vector<uint8> data = MakeData(1000);
		FakeServer srv([&](Conn& c, const Msg& r) { ServeNormally(c, r, data); });
		ClientRun r = RunClient(srv.Port(), "missing.bin", 2, "msc2");

		Assert::IsTrue(r.finished, L"klijent nije zavrsio u roku");
		Assert::AreEqual((DWORD)2, r.exitCode, L"ocekivan DOWNLOAD_ERR (exit 2)");
		Assert::AreEqual((size_t)1, srv.Count(MSG_GET_INFO), L"jedan GET_INFO");
		Assert::AreEqual((size_t)0, srv.Count(MSG_GET_SEGMENT), L"posle greske ne sme da se trazi segment");
	}

	/* ===== MSC 3: Neispravan opseg (server odbija segment) ===== */

	// SDL: Worker RECEIVING/ERROR -> SEGMENT_ERR; Manager RETRY_LEFT=YES (MAX_RETRY puta), pa RETRY_LEFT=NO -> DOWNLOAD_ERR
	TEST_METHOD(Msc3_SegmentRejected_RetriesExhausted_DownloadFails)
	{
		std::vector<uint8> data = MakeData(2000);
		FakeServer srv([&](Conn& c, const Msg& r) {
			if (r.code == MSG_GET_SEGMENT) c.Send(Msg(MSG_ERROR).Dword(P_ERR_CODE, ERR_BAD_RANGE));
			else ServeNormally(c, r, data);
		});
		ClientRun r = RunClient(srv.Port(), "test.bin", 1, "msc3");

		Assert::IsTrue(r.finished, L"klijent nije zavrsio u roku");
		Assert::AreEqual((DWORD)2, r.exitCode, L"ocekivan DOWNLOAD_ERR");
		Assert::AreEqual((size_t)(1 + MAX_RETRY), srv.Count(MSG_GET_SEGMENT), L"prvi pokusaj + MAX_RETRY ponavljanja");
	}

	/* ===== MSC 4: prekid prenosa i nastavak od mesta prekida ===== */

	// Veza se prekine usred segmenta. SDL: Worker RECEIVING/CONN_LOST -> SEGMENT_ERR(primljeno);
	// Manager RETRY_LEFT=YES -> START_SEGMENT za OSTATAK (offset + primljeno, duzina - primljeno), upis u isti part fajl
	TEST_METHOD(Msc4_ConnectionLostMidTransfer_ResumesFromReceivedOffset)
	{
		std::vector<uint8> data = MakeData(6000);
		std::atomic<int> segRequests(0);
		FakeServer srv([&](Conn& c, const Msg& r) {
			if (r.code == MSG_GET_SEGMENT && segRequests.fetch_add(1) == 0) {
				StreamData(c, data, r.DwordOr(P_OFFSET, 0), r.DwordOr(P_LENGTH, 0), 2000);   // samo 2000 B
				c.Close();                                                                    // pa prekid veze
			}
			else ServeNormally(c, r, data);
		});
		ClientRun r = RunClient(srv.Port(), "test.bin", 1, "msc4_connlost");

		Assert::AreEqual((DWORD)0, r.exitCode, L"posle ponovnog pokusaja ocekivan DOWNLOAD_OK");
		std::vector<Range> segs = SegmentRequests(srv);
		Assert::AreEqual((size_t)2, segs.size(), L"dva GET_SEGMENT (prvi i nastavak)");
		Assert::IsTrue(segs[0] == Range(0, 6000), L"prvi zahtev: ceo segment");
		Assert::IsTrue(segs[1] == Range(2000, 4000), L"nastavak: od offseta 2000, duzina 4000");
		AssertOutputEquals(r, data);
	}

	// Server prestane da salje, a veza ostane otvorena -> ISTEK TAJMERA t_data (T_DATA_COUNT), pa nastavak.
	// SDL: Worker RECEIVING/t_data -> SEGMENT_ERR; Manager RETRY_LEFT=YES. (MSC 4 "Istek tajmera t_data")
	TEST_METHOD(Msc4_DataTimeout_ResumesFromReceivedOffset)
	{
		std::vector<uint8> data = MakeData(6000);
		std::atomic<int> segRequests(0);
		FakeServer srv([&](Conn& c, const Msg& r) {
			if (r.code == MSG_GET_SEGMENT && segRequests.fetch_add(1) == 0) {
				StreamData(c, data, r.DwordOr(P_OFFSET, 0), r.DwordOr(P_LENGTH, 0), 2000);
				c.WaitPeerClose(15000);        // tisina dok klijent sam ne zatvori vezu (posle isteka t_data)
			}
			else ServeNormally(c, r, data);
		});
		ClientRun r = RunClient(srv.Port(), "test.bin", 1, "msc4_timeout");

		Assert::AreEqual((DWORD)0, r.exitCode, L"posle ponovnog pokusaja ocekivan DOWNLOAD_OK");
		Assert::IsTrue(r.elapsedMs >= 2000, L"pre ponovnog pokusaja mora da istekne t_data (~3 s)");
		std::vector<Range> segs = SegmentRequests(srv);
		Assert::AreEqual((size_t)2, segs.size(), L"dva GET_SEGMENT");
		Assert::IsTrue(segs[1] == Range(2000, 4000), L"nastavak od offseta 2000");
		AssertOutputEquals(r, data);
	}

	// Server javi SEGMENT_DONE, a poslao je manje bajtova nego sto je traženo.
	// SDL: Worker SEGMENT_DONE -> BYTES_OK=NO -> SEGMENT_ERR; Manager RETRY_LEFT=YES
	TEST_METHOD(Sdl_Worker_SegmentDoneWithMissingBytes_BytesOkNo_Retries)
	{
		std::vector<uint8> data = MakeData(6000);
		std::atomic<int> segRequests(0);
		FakeServer srv([&](Conn& c, const Msg& r) {
			if (r.code == MSG_GET_SEGMENT && segRequests.fetch_add(1) == 0) {
				StreamData(c, data, r.DwordOr(P_OFFSET, 0), r.DwordOr(P_LENGTH, 0), 2000);
				c.Send(Msg(MSG_SEGMENT_DONE));                       // "gotovo", a fali 4000 B
			}
			else ServeNormally(c, r, data);
		});
		ClientRun r = RunClient(srv.Port(), "test.bin", 1, "sdl_bytesok");

		Assert::AreEqual((DWORD)0, r.exitCode, L"ocekivan DOWNLOAD_OK posle nastavka");
		std::vector<Range> segs = SegmentRequests(srv);
		Assert::AreEqual((size_t)2, segs.size(), L"dva GET_SEGMENT");
		Assert::IsTrue(segs[1] == Range(2000, 4000), L"nastavak za ostatak");
		AssertOutputEquals(r, data);
	}

	/* ===== MSC 5: Istek tajmera t_resp ===== */

	// Server prihvati vezu i primi GET_INFO, ali ne odgovara. SDL: Worker WAIT_INFO/t_resp -> INFO_ERR; Manager -> DOWNLOAD_ERR
	TEST_METHOD(Msc5_NoResponseToGetInfo_TimerRespExpires)
	{
		FakeServer srv([&](Conn& c, const Msg& r) {
			c.WaitPeerClose(12000);            // ne odgovara; ceka da klijent odustane
		});
		ClientRun r = RunClient(srv.Port(), "test.bin", 2, "msc5");

		Assert::IsTrue(r.finished, L"klijent nije zavrsio u roku");
		Assert::AreEqual((DWORD)2, r.exitCode, L"ocekivan DOWNLOAD_ERR");
		Assert::IsTrue(r.elapsedMs >= 2000, L"mora da protekne t_resp (~3 s) pre odustajanja");
		Assert::AreEqual((size_t)0, srv.Count(MSG_GET_SEGMENT), L"nema GET_SEGMENT");
	}

	/* ===== Dodatne grane SDL-a ===== */

	// Neispravan broj veza se odbija u main-u (exit 1), pre nego sto se bilo sta posalje serveru.
	// (Grana PARAMS_OK=NO u Manageru se iz spoljnog procesa ne moze izazvati: main je ranije odbije.)
	TEST_METHOD(Args_InvalidConnectionCount_IsRejected)
	{
		ClientRun r0 = RunClient(NextPort(), "test.bin", 0, "args_zero", 15000);
		Assert::IsTrue(r0.finished, L"klijent nije zavrsio u roku");
		Assert::AreEqual((DWORD)1, r0.exitCode, L"0 veza: ocekivan exit 1");
		ClientRun r9 = RunClient(NextPort(), "test.bin", (unsigned)MAX_CONN + 1, "args_toomany", 15000);
		Assert::IsTrue(r9.finished, L"klijent nije zavrsio u roku");
		Assert::AreEqual((DWORD)1, r9.exitCode, L"vise od MAX_CONN veza: ocekivan exit 1");
	}

	// Server nije pokrenut. SDL: Worker IDLE/START_INFO, ESTABLISH_CONNECTION -> CONN_OK=NO -> INFO_ERR
	TEST_METHOD(Sdl_Worker_ConnectionRefused_ConnOkNo)
	{
		uint16 port = NextPort();                     // nista ne slusa na ovom portu
		ClientRun r = RunClient(port, "test.bin", 1, "sdl_refused", 20000);

		Assert::IsTrue(r.finished, L"klijent nije zavrsio u roku");
		Assert::AreEqual((DWORD)2, r.exitCode, L"ocekivan DOWNLOAD_ERR");
	}

};

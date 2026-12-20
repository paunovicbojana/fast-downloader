#pragma once
/* Format poruka na zici (kako ga salju i ocekuju pravi Server.exe i Client.exe):
 *
 *   [TPKT: 2 bajta, big endian = duzina tela]
 *   [telo = FSM header (21 B) + info]
 *   header: [0]from_automate [1]from_group [2]to_automate [3]to_group
 *           [4..5]kod poruke (LE) [6..9]from_obj [10..13]to_obj [14..17]call_id
 *           [18]info_coding [19..20]duzina info dela (LE)
 *   info  : parametri  [id: 2B LE][duzina: 2B LE][podaci]  ... zavrsava se sa [0x0000]
 *           (kernel u duzinu info dela racuna i taj zavrsni marker)
 */
#include <vector>
#include <string>
#include <algorithm>
#include <cstring>
#include "Constants.h"      // kodovi poruka i parametara - iste konstante kao u pravom kodu

namespace fdt {

const size_t HEADER_LEN = 21;

struct Param {
	uint16 id;
	std::vector<uint8> data;
};

struct Msg {
	uint16 code;
	std::vector<Param> params;

	explicit Msg(uint16 c = 0) : code(c) {}

	Msg& Dword(uint16 id, uint32 v) {
		Param p; p.id = id; p.data.resize(4);
		memcpy(&p.data[0], &v, 4);
		params.push_back(p);
		return *this;
	}
	Msg& Str(uint16 id, const std::string& s) {          // sa zavrsnom nulom, kao AddStringParam
		Param p; p.id = id;
		p.data.assign(s.begin(), s.end());
		p.data.push_back(0);
		params.push_back(p);
		return *this;
	}
	Msg& Bytes(uint16 id, const uint8* d, size_t n) {
		Param p; p.id = id;
		p.data.assign(d, d + n);
		params.push_back(p);
		return *this;
	}
	const Param* Find(uint16 id) const {
		for (size_t i = 0; i < params.size(); i++)
			if (params[i].id == id) return &params[i];
		return NULL;
	}
	bool GetDword(uint16 id, uint32& v) const {
		const Param* p = Find(id);
		if (p == NULL || p->data.size() != 4) return false;
		memcpy(&v, &p->data[0], 4);
		return true;
	}
	uint32 DwordOr(uint16 id, uint32 def) const { uint32 v = def; GetDword(id, v); return v; }
	std::string GetStr(uint16 id) const {
		const Param* p = Find(id);
		if (p == NULL || p->data.empty()) return std::string();
		return std::string((const char*)&p->data[0], strnlen_safe(p));
	}
private:
	static size_t strnlen_safe(const Param* p) {
		size_t n = 0;
		while (n < p->data.size() && p->data[n] != 0) n++;
		return n;
	}
};

inline bool ParamLess(const Param& a, const Param& b) { return a.id < b.id; }

/* poruka -> bajtovi za slanje (TPKT + header + info) */
inline std::vector<uint8> Encode(const Msg& m) {
	std::vector<Param> ps = m.params;
	std::stable_sort(ps.begin(), ps.end(), ParamLess);     // kernel drzi parametre sortirane po kodu

	std::vector<uint8> info;
	for (size_t i = 0; i < ps.size(); i++) {
		uint16 len = (uint16)ps[i].data.size();
		info.push_back((uint8)(ps[i].id & 0xFF));  info.push_back((uint8)(ps[i].id >> 8));
		info.push_back((uint8)(len & 0xFF));       info.push_back((uint8)(len >> 8));
		info.insert(info.end(), ps[i].data.begin(), ps[i].data.end());
	}
	info.push_back(0); info.push_back(0);                  // kraj parametara

	std::vector<uint8> body(HEADER_LEN, 0);
	body[4] = (uint8)(m.code & 0xFF);  body[5] = (uint8)(m.code >> 8);
	body[19] = (uint8)(info.size() & 0xFF);  body[20] = (uint8)(info.size() >> 8);
	body.insert(body.end(), info.begin(), info.end());

	std::vector<uint8> out;
	out.push_back((uint8)((body.size() >> 8) & 0xFF));
	out.push_back((uint8)(body.size() & 0xFF));
	out.insert(out.end(), body.begin(), body.end());
	return out;
}

/* telo poruke (bez TPKT-a) -> Msg */
inline bool Decode(const uint8* body, size_t len, Msg& out) {
	if (len < HEADER_LEN) return false;
	out = Msg((uint16)(body[4] | (body[5] << 8)));
	size_t infoLen = (size_t)(body[19] | (body[20] << 8));
	if (HEADER_LEN + infoLen > len) return false;
	size_t off = HEADER_LEN, end = HEADER_LEN + infoLen;
	while (off + 2 <= end) {
		uint16 id = (uint16)(body[off] | (body[off + 1] << 8));
		if (id == 0) break;                                // kraj parametara
		if (off + 4 > end) return false;
		size_t plen = (size_t)(body[off + 2] | (body[off + 3] << 8));
		if (off + 4 + plen > end) return false;
		Param p; p.id = id;
		p.data.assign(body + off + 4, body + off + 4 + plen);
		out.params.push_back(p);
		off += 4 + plen;
	}
	return true;
}

} // namespace fdt

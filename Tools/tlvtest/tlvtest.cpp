// MMT/TLVの番組情報解析と部品の試験。合成したデータを使う。 make -C Tools/tlvtest
#include "../../Common/EpgDataCap3Def.h"
#include "../../Common/TlvUtil.h"
#include "../../Common/ErrDef.h"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

extern "C" {
DWORD SetLogoTypeFlagsEP(DWORD id, DWORD flags, const WORD** additionalNeededPids);
DWORD EnumLogoListEP(DWORD id, BOOL (CALLBACK *enumLogoListProc)(DWORD, const LOGO_INFO*, void*), void* param);
DWORD InitializeEP(BOOL asyncFlag, DWORD* id);
DWORD UnInitializeEP(DWORD id);
DWORD AddTLVPacketEP(DWORD id, const BYTE* data, DWORD size);
DWORD GetTSIDEP(DWORD id, WORD* originalNetworkID, WORD* transportStreamID);
DWORD GetServiceListActualEP(DWORD id, DWORD* serviceListSize, SERVICE_INFO** serviceList);
DWORD GetEpgInfoEP(DWORD id, WORD onid, WORD tsid, WORD sid, BOOL nextFlag, EPG_EVENT_INFO** epgInfo);
DWORD GetEpgInfoListEP(DWORD id, WORD onid, WORD tsid, WORD sid, DWORD* size, EPG_EVENT_INFO** list);
}

typedef std::vector<BYTE> B;
static int failures = 0;
#define CHECK(x) do{ if( !(x) ){ printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } }while(0)

static void U16(B& b, unsigned v) { b.push_back((BYTE)(v >> 8)); b.push_back((BYTE)v); }
static void U32(B& b, unsigned v) { U16(b, v >> 16); U16(b, v & 0xFFFF); }
static void Append(B& b, const B& a) { b.insert(b.end(), a.begin(), a.end()); }
static void Str(B& b, const std::string& s) { b.insert(b.end(), s.begin(), s.end()); }

static B Tlv(BYTE type, const B& payload)
{
	B r = {0x7F, type};
	U16(r, (unsigned)payload.size());
	Append(r, payload);
	return r;
}

static B Mmtp(WORD packetID, unsigned seq, BYTE payloadType, const B& payload)
{
	B r = {0x00, 0x10, 0x61, 0x00, payloadType}; //CID=1, IPヘッダ省略
	U16(r, packetID);
	U32(r, 0);
	U32(r, seq);
	Append(r, payload);
	return Tlv(0x03, r);
}

//CRCは解析器が確かめないので0
static B Section(BYTE tableID, const B& body, bool syntax = true)
{
	B r = {tableID};
	U16(r, (syntax ? 0xF000 : 0x7000) | (unsigned)(body.size() + 4));
	Append(r, body);
	U32(r, 0);
	return r;
}

static B Message(WORD packetID, unsigned seq, const B& section)
{
	B payload = {0x00, 0x00, 0x80, 0x00, 0x00}; //分割なし, M2セクションメッセージ
	U16(payload, (unsigned)section.size());
	Append(payload, section);
	return Mmtp(packetID, seq, 0x02, payload);
}

static B Sdt()
{
	const std::string provider = "NH";
	const std::string name = "テレビ";
	B desc = {0x01, (BYTE)provider.size()};
	Str(desc, provider);
	desc.push_back((BYTE)name.size());
	Str(desc, name);
	B d;
	U16(d, 0x8019);
	d.push_back((BYTE)desc.size());
	Append(d, desc);
	B b;
	U16(b, 0xB110); //tlv_stream_id
	Append(b, {0xC1, 0, 0});
	U16(b, 0x000B); //original_network_id
	b.push_back(0xFF);
	U16(b, 0x0065); //service_id
	b.push_back(0xFF);
	U16(d, 0x8025); //ロゴ伝送(type 1, logo_id 0x97)
	Append(d, {7, 0x01, 0xFE, 0x97, 0xF0, 0x02, 0x00, 0x97});
	U16(b, 0x8000 | (unsigned)d.size());
	Append(b, d);
	return Section(0x9F, b);
}

//MH-CDTのロゴ(logo_type 5, logo_id 0x97)
static B Cdt()
{
	B png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 0x0D, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0, 0, 0, 0, 0};
	B b;
	U16(b, 0x0097); //download_data_id
	Append(b, {0xC1, 0, 0});
	U16(b, 0x000B);
	b.push_back(0x01); //data_type
	U16(b, 0xF000);
	Append(b, {0x05, 0xFE, 0x97, 0xF0, 0x01});
	U16(b, (unsigned)png.size());
	Append(b, png);
	return Section(0xA2, b);
}

//2026-12-30のMJDは61404
static B Tot(BYTE hourBcd = 0x12)
{
	B b;
	U16(b, 61404);
	Append(b, {hourBcd, 0x00, 0x00});
	U16(b, 0xF000);
	return Section(0xA1, b, false);
}

static B Event(WORD eventID, BYTE hourBcd, const std::string& name, const std::string& text)
{
	B sd;
	Str(sd, "jpn");
	sd.push_back((BYTE)name.size());
	Str(sd, name);
	U16(sd, (unsigned)text.size());
	Str(sd, text);
	B d;
	U16(d, 0xF001);
	U16(d, (unsigned)sd.size());
	Append(d, sd);
	U16(d, 0x8012);
	Append(d, {2, 0x01, 0xFF}); //ジャンル
	U16(d, 0x8010); //映像(2160p 16:9)
	Append(d, {8, 0x63, 0x80 | 0x08, 0x00, 0x00, 0x10, 'j', 'p', 'n'});
	U16(d, 0x800C); //共有
	Append(d, {5, 0x11, 0x00, 0x66, 0x00, (BYTE)eventID});
	B e;
	U16(e, eventID);
	U16(e, 61404);
	Append(e, {hourBcd, 0x00, 0x00});
	Append(e, {0x01, 0x00, 0x00}); //1時間
	U16(e, 0x8000 | (unsigned)d.size());
	Append(e, d);
	return e;
}

static B Eit(BYTE tableID, BYTE section, BYTE lastSection, const B& events)
{
	B b;
	U16(b, 0x0065);
	Append(b, {0xC1, section, lastSection});
	U16(b, 0xB110);
	U16(b, 0x000B);
	Append(b, {lastSection, tableID});
	Append(b, events);
	return Section(tableID, b);
}

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	B stream;
	Append(stream, Message(0x8004, 1, Sdt()));
	Append(stream, Message(0x8005, 1, Tot()));
	Append(stream, Message(0x8000, 1, Eit(0x8B, 0, 1, Event(100, 0x12, "現在の番組", "説明1"))));
	Append(stream, Message(0x8000, 2, Eit(0x8B, 1, 1, Event(101, 0x13, "次の番組", "説明2"))));
	Append(stream, Message(0x8000, 3, Eit(0x8C, 0, 0, Event(200, 0x20, "予定の番組", "説明3"))));
	Append(stream, Mmtp(0xF300, 1, 0x00, B(100, 0xAA))); //映像
	Append(stream, Mmtp(0xF300, 4, 0x00, B(100, 0xAA))); //2個欠落
	Append(stream, Tlv(0xFF, B(10, 0xFF)));

	//任意の位置で区切っても同じ並びになる(先頭のごみは捨てる)
	B input = {1, 2, 3, 0x7F, 0x00};
	Append(input, stream);
	Append(input, stream);
	B twice = stream;
	Append(twice, stream);
	for( size_t step : {1, 7, 100, 4096} ){
		CTlvAlign align;
		B out;
		for( size_t i = 0; i < input.size(); i += step ){
			align.Push(input.data() + i, std::min(step, input.size() - i), out);
		}
		CHECK(out == twice);
	}
	CTlvDropCounter drop;
	drop.Add(stream.data(), stream.size());
	CHECK(drop.GetDrop() == 2);
	//IPヘッダ付き(0x60)の形式も同じ連番として数える
	{
		B full = {0x00, 0x10, 0x60};
		full.resize(full.size() + 42);
		B head = {0x00, 0x00, 0x01, 0x00, 0, 0, 0, 0, 0, 0, 0, 101};
		Append(full, head);
		B seq = Mmtp(0x100, 100, 0x00, B(4));
		Append(seq, Tlv(0x03, full));
		Append(seq, Mmtp(0x100, 102, 0x00, B(4)));
		CTlvDropCounter d;
		d.Add(seq.data(), seq.size());
		CHECK(d.GetDrop() == 0);
	}
	int signalling = 0;
	ForEachTlvPacket(stream.data(), stream.size(), [&](const BYTE* p, size_t n) { signalling += IsTlvSignallingPacket(p, n); });
	CHECK(signalling == 5);
	//ほかのサービスの映像だけを除く
	{
		B seq = Mmtp(0x100, 1, 0x00, B(4));
		Append(seq, Mmtp(0x200, 1, 0x00, B(4)));
		Append(seq, Mmtp(0x200, 2, 0x02, B(4)));
		B out;
		FilterTlvPackets(seq.data(), seq.size(), std::vector<unsigned short>{0x200}, out);
		CHECK(out.size() == seq.size() / 3 * 2);
	}
	//TSのようなでたらめなデータをTLVと判定しない
	{
		CTlvAlign align;
		B out, block(48128);
		unsigned x = 1;
		for( int i = 0; i < 4000; i++ ){
			for( BYTE& v : block ){
				x = x * 1103515245 + 12345;
				v = (BYTE)(x >> 16);
			}
			align.Push(block.data(), block.size(), out);
		}
		CHECK(out.empty());
	}
	CHECK(ToMmtsFileName(L"a/b.c/番組.ts") == L"a/b.c/番組.mmts");
	CHECK(ToMmtsFileName(L"a/b.c/x") == L"a/b.c/x.mmts");
	CHECK(ToMmtsRelatedExt(L".ts.err") == L".mmts.err");
	CHECK(IsMmtsFilePath(L"x.MMTS"));

	DWORD id;
	CHECK(InitializeEP(FALSE, &id) == NO_ERR);
	const WORD* logoPids = nullptr;
	SetLogoTypeFlagsEP(id, 0x3F, &logoPids);
	CHECK(AddTLVPacketEP(id, stream.data(), (DWORD)stream.size()) == NO_ERR);
	WORD onid = 0;
	WORD tsid = 0;
	CHECK(GetTSIDEP(id, &onid, &tsid) == NO_ERR);
	CHECK(onid == 0x000B && tsid == 0xB110);
	DWORD n = 0;
	SERVICE_INFO* services = nullptr;
	CHECK(GetServiceListActualEP(id, &n, &services) == NO_ERR);
	CHECK(n == 1);
	if( n == 1 ){
		CHECK(services[0].service_id == 0x65);
		CHECK(services[0].extInfo && std::wstring(services[0].extInfo->service_name) == L"テレビ");
		CHECK(services[0].extInfo && services[0].extInfo->service_type == 1);
	}
	EPG_EVENT_INFO* info = nullptr;
	CHECK(GetEpgInfoEP(id, onid, tsid, 0x65, FALSE, &info) == NO_ERR);
	CHECK(info != nullptr);
	if( info ){
		CHECK(info->event_id == 100);
		CHECK(info->start_time.wHour == 12 && info->start_time.wDay == 30 && info->start_time.wMonth == 12);
		CHECK(info->durationSec == 3600);
		CHECK(info->shortInfo && std::wstring(info->shortInfo->event_name) == L"現在の番組");
		CHECK(info->contentInfo && info->contentInfo->listSize == 1);
		CHECK(info->componentInfo && info->componentInfo->stream_content == 9 && info->componentInfo->component_type == 0x93);
		CHECK(info->eventGroupInfo && info->eventGroupInfo->event_count == 1 && info->eventGroupInfo->eventDataList[0].service_id == 0x66);
	}
	info = nullptr;
	CHECK(GetEpgInfoEP(id, onid, tsid, 0x65, TRUE, &info) == NO_ERR);
	CHECK(info && info->event_id == 101);
	DWORD count = 0;
	EPG_EVENT_INFO* list = nullptr;
	CHECK(GetEpgInfoListEP(id, onid, tsid, 0x65, &count, &list) == NO_ERR);
	bool found = false;
	for( DWORD i = 0; i < count; i++ ){
		found = found || (list[i].event_id == 200 && list[i].start_time.wHour == 20);
	}
	CHECK(found);

	//ロゴはSDTで参照しているサービスと結びつく
	B logo = Message(0x8006, 1, Cdt());
	Append(logo, Message(0x8004, 2, Sdt()));
	Append(logo, Tlv(0xFF, B(10, 0xFF)));
	CHECK(AddTLVPacketEP(id, logo.data(), (DWORD)logo.size()) == NO_ERR);
	int logoServices = 0;
	EnumLogoListEP(id, [](DWORD size, const LOGO_INFO* list, void* param) -> BOOL {
		for( DWORD i = 0; list && i < size; i++ ){
			if( list[i].onid == 0x000B && list[i].id == 0x97 && list[i].type == 5 && list[i].serviceListSize == 1 ){
				*static_cast<int*>(param) += list[i].serviceList[0] == 0x65;
			}
		}
		return TRUE;
	}, &logoServices);
	CHECK(logoServices == 1);

	//番組が切り替わると次の番組が現在の番組になる
	B next = Message(0x8005, 2, Tot(0x13));
	Append(next, Message(0x8000, 4, Eit(0x8B, 0, 1, Event(101, 0x13, "次の番組", "説明2"))));
	Append(next, Tlv(0xFF, B(10, 0xFF)));
	CHECK(AddTLVPacketEP(id, next.data(), (DWORD)next.size()) == NO_ERR);
	info = nullptr;
	CHECK(GetEpgInfoEP(id, onid, tsid, 0x65, FALSE, &info) == NO_ERR);
	CHECK(info && info->event_id == 101);
	UnInitializeEP(id);
	printf("%s (%d failures)\n", failures ? "NG" : "OK", failures);
	return failures != 0;
}

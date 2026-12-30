// TLVのファイルを番組情報エンジンに読ませて結果を表示する。 make -C Tools/tlvtest obj/tlvdump
#include "../../Common/EpgDataCap3Def.h"
#include "../../Common/TlvUtil.h"
#include "../../Common/ErrDef.h"
#include <cstdio>
#include <string>
#include <vector>

extern "C" {
DWORD InitializeEP(BOOL asyncFlag, DWORD* id);
DWORD AddTLVPacketEP(DWORD id, const BYTE* data, DWORD size);
DWORD GetTSIDEP(DWORD id, WORD* originalNetworkID, WORD* transportStreamID);
DWORD GetServiceListActualEP(DWORD id, DWORD* serviceListSize, SERVICE_INFO** serviceList);
DWORD GetEpgInfoEP(DWORD id, WORD onid, WORD tsid, WORD sid, BOOL nextFlag, EPG_EVENT_INFO** epgInfo);
DWORD GetEpgInfoListEP(DWORD id, WORD onid, WORD tsid, WORD sid, DWORD* size, EPG_EVENT_INFO** list);
DWORD GetServiceListEpgDBEP(DWORD id, DWORD* serviceListSize, SERVICE_INFO** serviceList);
DWORD SetLogoTypeFlagsEP(DWORD id, DWORD flags, const WORD** additionalNeededPids);
DWORD EnumLogoListEP(DWORD id, BOOL (CALLBACK *enumLogoListProc)(DWORD, const LOGO_INFO*, void*), void* param);
}

static std::string U8(const wchar_t* w)
{
	std::string r;
	for( ; w && *w; w++ ){
		unsigned c = (unsigned)*w;
		if( c < 0x80 ){
			r += (char)c;
		}else if( c < 0x800 ){
			r += (char)(0xC0 | c >> 6); r += (char)(0x80 | (c & 63));
		}else if( c < 0x10000 ){
			r += (char)(0xE0 | c >> 12); r += (char)(0x80 | (c >> 6 & 63)); r += (char)(0x80 | (c & 63));
		}else{
			r += (char)(0xF0 | c >> 18); r += (char)(0x80 | (c >> 12 & 63)); r += (char)(0x80 | (c >> 6 & 63)); r += (char)(0x80 | (c & 63));
		}
	}
	return r;
}

static void PrintEvent(const char* head, const EPG_EVENT_INFO& e)
{
	printf("  %s id=%u %04d-%02d-%02d %02d:%02d %us %s%s%s%s\n", head, e.event_id,
	       e.start_time.wYear, e.start_time.wMonth, e.start_time.wDay, e.start_time.wHour, e.start_time.wMinute, (unsigned)e.durationSec,
	       e.shortInfo ? U8(e.shortInfo->event_name).c_str() : "(名前なし)",
	       e.extInfo ? " [詳細]" : "", e.contentInfo ? " [ジャンル]" : "", e.audioInfo ? " [音声]" : "");
	if( e.componentInfo ){ printf("       video type=0x%02X%02X tag=%u\n", e.componentInfo->stream_content, e.componentInfo->component_type, e.componentInfo->component_tag); }
	if( e.eventGroupInfo ){ printf("       group %u events\n", e.eventGroupInfo->event_count); }
	if( e.eventRelayInfo ){ printf("       relay type=%u %u events\n", e.eventRelayInfo->group_type, e.eventRelayInfo->event_count); }
}

int main(int argc, char** argv)
{
	for( int f = 1; f < argc; f++ ){
		FILE* fp = fopen(argv[f], "rb");
		if( !fp ){
			return 1;
		}
		DWORD id;
		InitializeEP(FALSE, &id);
		const WORD* logoPids = nullptr;
		SetLogoTypeFlagsEP(id, 0x3F, &logoPids);
		CTlvAlign align;
		CTlvDropCounter drop;
		std::vector<BYTE> buff(65536), packets, signal;
		unsigned long long total = 0, signalSize = 0;
		for( size_t n; (n = fread(buff.data(), 1, buff.size(), fp)) != 0; ){
			packets.clear();
			align.Push(buff.data(), n, packets);
			drop.Add(packets.data(), packets.size());
			signal.clear();
			ForEachTlvPacket(packets.data(), packets.size(), [&](const BYTE* p, size_t len) {
				if( IsTlvSignallingPacket(p, len) ){
					signal.insert(signal.end(), p, p + len);
				}
			});
			total += packets.size();
			signalSize += signal.size();
			if( !signal.empty() ){
				AddTLVPacketEP(id, signal.data(), (DWORD)signal.size());
			}
		}
		fclose(fp);
		WORD onid = 0, tsid = 0;
		DWORD ret = GetTSIDEP(id, &onid, &tsid);
		printf("%s: bytes=%llu signalling=%llu drop=%llu TSID=%s onid=0x%04X tsid=0x%04X\n", argv[f], total, signalSize,
		       drop.GetDrop(), ret == NO_ERR ? "ok" : "none", onid, tsid);
		DWORD n = 0;
		SERVICE_INFO* s = nullptr;
		if( GetServiceListActualEP(id, &n, &s) == NO_ERR ){
			for( DWORD i = 0; i < n; i++ ){
				WORD sid = s[i].service_id;
				printf(" service 0x%04X type=0x%02X %s\n", sid, s[i].extInfo ? s[i].extInfo->service_type : 0,
				       s[i].extInfo ? U8(s[i].extInfo->service_name).c_str() : "");
				EPG_EVENT_INFO* e = nullptr;
				if( GetEpgInfoEP(id, onid, tsid, sid, FALSE, &e) == NO_ERR ){ PrintEvent("now ", *e); }
				if( GetEpgInfoEP(id, onid, tsid, sid, TRUE, &e) == NO_ERR ){ PrintEvent("next", *e); }
			}
		}
		EnumLogoListEP(id, [](DWORD size, const LOGO_INFO* list, void*) -> BOOL {
			for( DWORD i = 0; list && i < size; i++ ){
				printf(" logo onid=0x%04X id=%u type=%u bytes=%u services=%u\n", list[i].onid, list[i].id, list[i].type, (unsigned)list[i].dataSize,
				       (unsigned)list[i].serviceListSize);
			}
			return TRUE;
		}, nullptr);
		n = 0;
		if( GetServiceListEpgDBEP(id, &n, &s) == NO_ERR ){
			for( DWORD i = 0; i < n; i++ ){
				DWORD count = 0;
				EPG_EVENT_INFO* list = nullptr;
				if( GetEpgInfoListEP(id, s[i].original_network_id, s[i].transport_stream_id, s[i].service_id, &count, &list) == NO_ERR ){
					printf(" epg onid=0x%04X tsid=0x%04X sid=0x%04X events=%u\n", s[i].original_network_id, s[i].transport_stream_id,
					       s[i].service_id, (unsigned)count);
					for( DWORD k = 0; k < count && k < 3; k++ ){ PrintEvent("sch ", list[k]); }
				}
			}
		}
	}
	return 0;
}

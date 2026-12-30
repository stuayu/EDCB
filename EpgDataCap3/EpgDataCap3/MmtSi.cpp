//このファイルと aribtlv/src/*.cpp はC++20でコンパイルする(プリコンパイル済みヘッダは使わない)
#include "MmtSi.h"
#include "aribtlv/src/compressed_ip_parser.hpp"

#include <algorithm>
#include <map>
#include <set>

using namespace aribtlv;

class CMmtSi::CImpl
{
public:
	explicit CImpl(IMmtSiSink& sink_)
		: sink(sink_),
		  ip(limits,
		     [](ServiceInfo) {},
		     [this](TrackInfo info) { return this->TrackID(info); },
		     [](detail::TimedAccessUnit) {},
		     [](ApplicationServiceInfo) {},
		     [](LayoutConfiguration) {},
		     [](DataAssetInfo) {},
		     [](DataUnit) {},
		     [this](SignallingMessage m) { this->OnMessage(m); },
		     [this](EventInfo e) { this->events.push_back(std::move(e)); },
		     [this](MhSdtSnapshot s) { this->OnSdt(s); },
		     [this](MhTotInfo t) { this->sink.OnMmtTot(t.time_unix_milliseconds); },
		     [](StreamEvent) {},
		     [](ViewerParticipationNotification) {},
		     [](ApplicationInfo) {},
		     [this](MptSnapshot s) { this->OnMpt(s); },
		     [](MhAitSnapshot) {},
		     [](DataTransmissionTable) {},
		     [](DataDirectoryTable) {},
		     [](DataAssetManagementTable) {},
		     [](IpDataFlow) {},
		     [](TransportNtpClock) {},
		     [](TlvNetworkInformation) {},
		     [](AddressMap) {},
		     [](RawSignallingTable) {},
		     [](UnknownDescriptor) {},
		     [](ErrorCode, std::uint64_t, bool, std::string) {}),
		  tlv(limits,
		      [this](const detail::TlvPacketView& packet) { this->ip.consume(packet); },
		      [this](std::uint64_t) { this->events.clear(); },
		      [](ErrorCode, std::uint64_t, bool, std::string) {}) {}

	void Push(const unsigned char* data, size_t size) { this->tlv.push(data, size); }

	std::vector<unsigned short> GetExcludePIDs(unsigned short serviceID) const
	{
		std::vector<unsigned short> r;
		auto own = this->servicePIDs.find(serviceID);
		if( own != this->servicePIDs.end() ){
			std::set<unsigned short> exclude;
			for( const auto& item : this->servicePIDs ){
				exclude.insert(item.second.begin(), item.second.end());
			}
			for( unsigned short pid : own->second ){
				exclude.erase(pid);
			}
			r.assign(exclude.begin(), exclude.end());
		}
		return r;
	}

private:
	//MPTを解析できるようにトラックには一意な番号を返しておく(映像などのデータは使わない)
	std::uint64_t TrackID(const TrackInfo& info)
	{
		auto ret = this->trackIDs.emplace(std::make_pair(info.context_id, info.packet_id), this->trackIDs.size() + 1);
		return ret.first->second;
	}

	//メッセージの解析後に呼ばれる。MH-EITのイベントはその直前にEventInfoとして届いている
	void OnMessage(const SignallingMessage& message)
	{
		//M2セクションメッセージ: message_id(2) version(1) length(2) セクション
		const std::vector<std::uint8_t>& d = message.data;
		if( message.message_id == 0x8000 && d.size() > 5 ){
			this->OnSection(d.data() + 5, d.size() - 5);
		}
		if( message.message_id == 0x8000 && d.size() >= 5 + 18 && d[5] >= 0x8B && d[5] <= 0x9B ){
			const std::uint8_t* s = d.data() + 5;
			if( (s[5] & 0x01) != 0 ){
				MMT_SI_EIT eit;
				eit.tableID = s[0];
				eit.serviceID = (unsigned short)(s[3] << 8 | s[4]);
				eit.version = (s[5] >> 1) & 0x1F;
				eit.sectionNumber = s[6];
				eit.lastSectionNumber = s[7];
				eit.tlvStreamID = (unsigned short)(s[8] << 8 | s[9]);
				eit.originalNetworkID = (unsigned short)(s[10] << 8 | s[11]);
				eit.segmentLastSectionNumber = s[12];
				eit.lastTableID = s[13];
				for( const EventInfo& e : this->events ){
					eit.events.push_back(Convert(e));
				}
				AddEventDescriptors(d.data() + 5, d.size() - 5, eit.events);
				this->sink.OnMmtEit(eit);
			}
		}
		this->events.clear();
	}

	static unsigned short Read16(const std::uint8_t* p) { return (unsigned short)(p[0] << 8 | p[1]); }

	//記述子のループ。f(タグ, 本体, 長さ)
	template<class F>
	static void ForEachDescriptor(const std::uint8_t* p, size_t size, F f)
	{
		for( size_t i = 0; i + 3 <= size; ){
			unsigned short tag = Read16(p + i);
			//タグの範囲で長さのバイト数が変わる(STD-B60)
			size_t lenSize = tag <= 0x3FFF || (tag >= 0x8000 && tag <= 0xEFFF) ? 1 : tag <= 0x6FFF || tag >= 0xF000 ? 2 : 4;
			if( i + 2 + lenSize > size ){
				break;
			}
			size_t len = 0;
			for( size_t k = 0; k < lenSize; k++ ){
				len = len << 8 | p[i + 2 + k];
			}
			i += 2 + lenSize;
			if( len > size - i ){
				break;
			}
			f(tag, p + i, len);
			i += len;
		}
	}

	//libaribtlvが取り出さない記述子(映像コンポーネント、イベントグループ)をセクションから読む
	static void AddEventDescriptors(const std::uint8_t* s, size_t size, std::vector<MMT_SI_EVENT>& events)
	{
		size_t end = (std::min<size_t>)(size, 3 + (Read16(s + 1) & 0x0FFF));
		if( end < 18 ){
			return;
		}
		end -= 4; //CRC
		for( size_t i = 14; i + 12 <= end; ){
			unsigned short eventID = Read16(s + i);
			size_t loopLen = Read16(s + i + 10) & 0x0FFF;
			i += 12;
			if( loopLen > end - i ){
				break;
			}
			auto itr = std::find_if(events.begin(), events.end(), [eventID](const MMT_SI_EVENT& e) { return e.eventID == eventID; });
			if( itr != events.end() ){
				ForEachDescriptor(s + i, loopLen, [&itr](unsigned short tag, const std::uint8_t* p, size_t len) {
					if( tag == 0x8010 && len >= 8 ){
						MMT_SI_VIDEO v;
						v.resolution = p[0] >> 4;
						v.aspect = p[0] & 0x0F;
						v.progressive = p[1] >> 7;
						v.componentTag = (unsigned char)Read16(p + 2);
						v.text.assign(reinterpret_cast<const char*>(p + 8), len - 8);
						itr->videos.push_back(std::move(v));
					}else if( tag == 0x800C && len >= 1 ){
						MMT_SI_EVENT_GROUP g;
						g.groupType = p[0] >> 4;
						size_t count = p[0] & 0x0F;
						if( 1 + count * 4 > len ){
							return;
						}
						if( g.groupType == 4 || g.groupType == 5 ){
							//他ネットワークの情報は後半のループ
							for( size_t k = 1 + count * 4; k + 8 <= len; k += 8 ){
								g.events.push_back({Read16(p + k), Read16(p + k + 2), Read16(p + k + 4), Read16(p + k + 6)});
							}
						}else{
							for( size_t k = 0; k < count; k++ ){
								g.events.push_back({0, 0, Read16(p + 1 + k * 4), Read16(p + 3 + k * 4)});
							}
						}
						itr->groups.push_back(std::move(g));
					}
				});
			}
			i += loopLen;
		}
	}

	//ロゴに関するテーブル
	void OnSection(const std::uint8_t* s, size_t size)
	{
		if( size < 3 || (s[0] != 0x9F && s[0] != 0xA2) ){
			return;
		}
		size_t end = (std::min<size_t>)(size, 3 + (Read16(s + 1) & 0x0FFF));
		if( end < 4 ){
			return;
		}
		end -= 4; //CRC
		if( s[0] == 0xA2 ){
			//MH-CDT。data_type 1はロゴ
			if( end >= 13 && s[10] == 0x01 ){
				size_t i = 13 + (Read16(s + 11) & 0x0FFF);
				if( i < end ){
					this->sink.OnMmtLogo(Read16(s + 8), s + i, end - i);
				}
			}
		}else if( end >= 11 ){
			//MH-SDT(自ストリーム)
			unsigned short onid = Read16(s + 8);
			for( size_t i = 11; i + 5 <= end; ){
				unsigned short serviceID = Read16(s + i);
				size_t loopLen = Read16(s + i + 3) & 0x0FFF;
				i += 5;
				if( loopLen > end - i ){
					break;
				}
				ForEachDescriptor(s + i, loopLen, [this, onid, serviceID](unsigned short tag, const std::uint8_t* p, size_t len) {
					if( tag == 0x8025 && len >= 3 && (p[0] == 1 || p[0] == 2) ){
						this->sink.OnMmtLogoService(onid, Read16(p + 1) & 0x1FF, serviceID);
					}
				});
				i += loopLen;
			}
		}
	}

	void OnMpt(const MptSnapshot& s)
	{
		if( s.package_id.size() < 2 ){
			return;
		}
		//package_idの下位16ビットはサービス識別
		unsigned short serviceID = Read16(s.package_id.data() + s.package_id.size() - 2);
		std::vector<unsigned short>& pids = this->servicePIDs[serviceID];
		pids.clear();
		for( const TrackInfo& v : s.tracks ){
			pids.push_back(v.packet_id);
		}
		for( const DataAssetInfo& v : s.data_assets ){
			pids.push_back(v.packet_id);
		}
	}

	static MMT_SI_EVENT Convert(const EventInfo& e)
	{
		MMT_SI_EVENT r;
		r.eventID = e.event_id;
		r.hasStartTime = e.start_time_unix_milliseconds.has_value();
		r.startTimeUnixMsec = e.start_time_unix_milliseconds.value_or(0);
		r.hasDuration = e.duration_seconds.has_value();
		r.durationSec = e.duration_seconds.value_or(0);
		r.runningStatus = e.running_status;
		r.freeCAMode = e.free_ca_mode;
		r.eventName = e.title;
		r.text = e.description;
		r.extendedText = e.extended_description;
		for( const ExtendedEventItem& item : e.extended_items ){
			r.extendedItems.emplace_back(item.description, item.value);
		}
		for( const ContentGenre& g : e.genres ){
			r.genres.push_back({g.level1, g.level2, g.user1, g.user2});
		}
		for( const EventAudioComponent& c : e.audio_components ){
			MMT_SI_AUDIO a;
			a.streamContent = c.audio.stream_content;
			a.componentType = c.audio.component_type;
			a.componentTag = (unsigned char)c.audio.component_tag;
			a.streamType = c.audio.stream_type;
			a.simulcastGroupTag = c.audio.simulcast_group_tag;
			a.multiLingual = c.audio.es_multi_lingual;
			a.mainComponent = c.audio.main_component;
			a.qualityIndicator = c.audio.quality_indicator;
			a.samplingRate = c.audio.sampling_rate_code;
			a.text = c.text;
			r.audios.push_back(std::move(a));
		}
		return r;
	}

	void OnSdt(const MhSdtSnapshot& s)
	{
		//0x9Fは自ストリーム
		if( s.table_id != 0x9F ){
			return;
		}
		std::vector<MMT_SI_SERVICE> list;
		for( const ServiceDescriptionInfo& v : s.services ){
			list.push_back({v.service_id, v.service_type, v.provider_name, v.service_name});
		}
		this->sink.OnMmtSdt(s.original_network_id, s.tlv_stream_id, list);
	}

	IMmtSiSink& sink;
	Limits limits;
	std::map<std::pair<std::uint32_t, std::uint16_t>, std::uint64_t> trackIDs;
	std::vector<EventInfo> events;
	std::map<unsigned short, std::vector<unsigned short>> servicePIDs;
	detail::CompressedIpParser ip;
	detail::TlvParser tlv;
};

CMmtSi::CMmtSi(IMmtSiSink& sink) : impl(new CImpl(sink)) {}
CMmtSi::~CMmtSi() {}
void CMmtSi::Push(const unsigned char* data, size_t size) { this->impl->Push(data, size); }
std::vector<unsigned short> CMmtSi::GetExcludePIDs(unsigned short serviceID) const { return this->impl->GetExcludePIDs(serviceID); }

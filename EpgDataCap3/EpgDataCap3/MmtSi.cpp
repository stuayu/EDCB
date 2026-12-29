//このファイルと aribtlv/src/*.cpp はC++20でコンパイルする(プリコンパイル済みヘッダは使わない)
#include "MmtSi.h"
#include "aribtlv/src/compressed_ip_parser.hpp"

#include <map>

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
		     [](MptSnapshot) {},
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
				this->sink.OnMmtEit(eit);
			}
		}
		this->events.clear();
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
	detail::CompressedIpParser ip;
	detail::TlvParser tlv;
};

CMmtSi::CMmtSi(IMmtSiSink& sink) : impl(new CImpl(sink)) {}
CMmtSi::~CMmtSi() {}
void CMmtSi::Push(const unsigned char* data, size_t size) { this->impl->Push(data, size); }

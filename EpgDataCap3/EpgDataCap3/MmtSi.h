#pragma once

// MMT-SI(ARIB STD-B60)の解析。同梱のlibaribtlv(aribtlv/README.txt)を使う。
// libaribtlvはC++20が必要なので、このヘッダはC++17のまま使える形にしている。

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct MMT_SI_SERVICE {
	unsigned short serviceID;
	unsigned char serviceType;
	std::string providerName; //文字列はすべてUTF-8
	std::string serviceName;
};

struct MMT_SI_AUDIO {
	unsigned char streamContent, componentType, componentTag, streamType, simulcastGroupTag;
	unsigned char multiLingual, mainComponent, qualityIndicator, samplingRate;
	std::string text;
};

struct MMT_SI_EVENT {
	unsigned short eventID;
	bool hasStartTime;
	long long startTimeUnixMsec;
	bool hasDuration;
	unsigned int durationSec;
	unsigned char runningStatus;
	bool freeCAMode;
	std::string eventName;
	std::string text;
	std::string extendedText;
	std::vector<std::pair<std::string, std::string>> extendedItems; //(項目名, 内容)
	std::vector<std::array<unsigned char, 4>> genres; //content_nibble_level_1, 2, user_nibble, user_nibble
	std::vector<MMT_SI_AUDIO> audios;
};

//MH-EITの1セクション(イベントが0個のこともある)
struct MMT_SI_EIT {
	unsigned char tableID, version, sectionNumber, lastSectionNumber;
	unsigned char segmentLastSectionNumber, lastTableID;
	unsigned short originalNetworkID, tlvStreamID, serviceID;
	std::vector<MMT_SI_EVENT> events;
};

class IMmtSiSink
{
public:
	virtual ~IMmtSiSink() {}
	//自ストリームのMH-SDT(全セクションがそろったとき)
	virtual void OnMmtSdt(unsigned short originalNetworkID, unsigned short tlvStreamID, const std::vector<MMT_SI_SERVICE>& services) = 0;
	virtual void OnMmtEit(const MMT_SI_EIT& eit) = 0;
	virtual void OnMmtTot(long long unixMsec) = 0;
};

class CMmtSi
{
public:
	explicit CMmtSi(IMmtSiSink& sink);
	~CMmtSi();
	CMmtSi(const CMmtSi&) = delete;
	CMmtSi& operator=(const CMmtSi&) = delete;

	//TLVのバイト列を与える(区切り位置は任意)
	void Push(const unsigned char* data, size_t size);

private:
	class CImpl;
	std::unique_ptr<CImpl> impl;
};

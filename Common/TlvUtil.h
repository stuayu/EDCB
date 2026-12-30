#pragma once

// MMT/TLV(ARIB STD-B32, STD-B60)をTSに変換せず扱うための小さな部品。Document/MmtTlv.txt

#include <algorithm>
#include <map>
#include <string>
#include <vector>

//任意の位置で区切られて届くTLVを、完全なパケットの並びにそろえる(0x7F, 種別, 長さ2バイト)
class CTlvAlign
{
public:
	void Clear()
	{
		this->buff.clear();
		this->synced = false;
	}

	//outの末尾に完全なパケットを追加する
	void Push(const unsigned char* data, size_t size, std::vector<unsigned char>& out)
	{
		this->buff.insert(this->buff.end(), data, data + size);
		size_t pos = 0;
		while( pos < this->buff.size() ){
			if( IsHeader(pos) == false ){
				this->synced = false;
				pos++;
				continue;
			}
			if( this->buff.size() - pos < 4 ){
				break;
			}
			size_t len = 4 + ((size_t)this->buff[pos + 2] << 8 | this->buff[pos + 3]);
			if( this->buff.size() - pos < len ){
				break;
			}
			if( this->synced == false ){
				//TSなどにも先頭らしい並びはまれに現れるので、同期するときは続くヘッダもまとめて確かめる
				size_t next = pos;
				int count = 0;
				for( ; count < SYNC_COUNT && next + 4 <= this->buff.size() && IsHeader(next); count++ ){
					next += 4 + ((size_t)this->buff[next + 2] << 8 | this->buff[next + 3]);
				}
				if( count < SYNC_COUNT ){
					if( next + 4 <= this->buff.size() ){
						pos++;
						continue;
					}
					break;
				}
				this->synced = true;
			}
			out.insert(out.end(), this->buff.begin() + pos, this->buff.begin() + pos + len);
			pos += len;
		}
		this->buff.erase(this->buff.begin(), this->buff.begin() + pos);
	}

private:
	static const int SYNC_COUNT = 8;

	bool IsHeader(size_t pos) const
	{
		if( this->buff[pos] != 0x7F ){
			return false;
		}
		if( pos + 1 >= this->buff.size() ){
			return true;
		}
		unsigned char type = this->buff[pos + 1];
		return type == 0x01 || type == 0x02 || type == 0x03 || type == 0xFE || type == 0xFF;
	}

	std::vector<unsigned char> buff;
	bool synced = false;
};

//完全なTLVパケットの並びを1つずつ取り出す。f(パケット先頭, ヘッダを含む長さ)
template<class F>
void ForEachTlvPacket(const unsigned char* data, size_t size, F f)
{
	for( size_t pos = 0; pos + 4 <= size; ){
		size_t len = 4 + ((size_t)data[pos + 2] << 8 | data[pos + 3]);
		if( data[pos] != 0x7F || pos + len > size ){
			break;
		}
		f(data + pos, len);
		pos += len;
	}
}

struct TLV_MMTP_HEADER {
	unsigned short contextID;
	unsigned short packetID;
	unsigned char payloadType; //0x00はMPU(映像・音声など)、0x02は制御メッセージ
	unsigned int sequence;     //packet_sequence_number
};

//圧縮IPパケット(TLV種別0x03)のMMTPヘッダを読む
inline bool ReadTlvMmtpHeader(const unsigned char* packet, size_t len, TLV_MMTP_HEADER& header)
{
	if( len < 4 + 3 + 12 || packet[1] != 0x03 ){
		return false;
	}
	//0x61はIPヘッダを省略、0x60はIPv6ヘッダ(ペイロード長を除く38バイト)とUDPポート(4バイト)が付く。
	//連番は両形式で通しなので、両方を読む必要がある
	size_t offset = packet[6] == 0x61 ? 7 : packet[6] == 0x60 ? 7 + 42 : 0;
	if( offset == 0 || len < offset + 12 ){
		return false;
	}
	const unsigned char* m = packet + offset;
	header.contextID = (unsigned short)((packet[4] << 8 | packet[5]) >> 4);
	header.packetID = (unsigned short)(m[2] << 8 | m[3]);
	header.payloadType = m[1] & 0x3F;
	header.sequence = (unsigned int)m[8] << 24 | (unsigned int)m[9] << 16 | (unsigned int)m[10] << 8 | m[11];
	return true;
}

//番組情報の解析と保存に必要なパケットかどうか(映像・音声などのMMTPパケットとNULLを除く)
inline bool IsTlvSignallingPacket(const unsigned char* packet, size_t len)
{
	if( len < 4 || packet[1] == 0xFF ){
		return false;
	}
	TLV_MMTP_HEADER header;
	//IPヘッダ付きの形式はコンテキストの確立に必要なので残す
	return ReadTlvMmtpHeader(packet, len, header) == false || header.payloadType == 0x02 || packet[6] == 0x60;
}

//excludePIDs(昇順)の映像・音声などのMMTPパケットを除いてoutに追加する
inline void FilterTlvPackets(const unsigned char* data, size_t size, const std::vector<unsigned short>& excludePIDs,
                             std::vector<unsigned char>& out)
{
	ForEachTlvPacket(data, size, [&](const unsigned char* packet, size_t len) {
		TLV_MMTP_HEADER h;
		if( ReadTlvMmtpHeader(packet, len, h) == false || h.payloadType != 0x00 || packet[6] == 0x60 ||
		    std::binary_search(excludePIDs.begin(), excludePIDs.end(), h.packetID) == false ){
			out.insert(out.end(), packet, packet + len);
		}
	});
}

//packet_sequence_numberの飛びからドロップを数える
class CTlvDropCounter
{
public:
	struct INFO {
		unsigned int lastSequence;
		unsigned long long total;
		unsigned long long drop;
	};

	void Clear() { this->info.clear(); this->drop = 0; }

	//dataは完全なTLVパケットの並び
	void Add(const unsigned char* data, size_t size)
	{
		ForEachTlvPacket(data, size, [this](const unsigned char* packet, size_t len) {
			TLV_MMTP_HEADER h;
			if( ReadTlvMmtpHeader(packet, len, h) ){
				auto ret = this->info.insert(std::make_pair((unsigned int)h.contextID << 16 | h.packetID, INFO{h.sequence, 0, 0}));
				INFO& item = ret.first->second;
				if( ret.second == false ){
					unsigned int diff = h.sequence - item.lastSequence;
					//大きく戻る・飛ぶのは送出側の不連続とみなして1回だけ数える
					unsigned long long lost = diff == 0 ? 0 : diff < 0x10000 ? diff - 1 : 1;
					item.drop += lost;
					this->drop += lost;
					item.lastSequence = h.sequence;
				}
				item.total++;
			}
		});
	}

	unsigned long long GetDrop() const { return this->drop; }
	//キーはcontextID<<16|packetID
	const std::map<unsigned int, INFO>& GetInfo() const { return this->info; }

private:
	std::map<unsigned int, INFO> info;
	unsigned long long drop = 0;
};

//録画ファイル名の拡張子を.mmtsにする
inline std::wstring ToMmtsFileName(const std::wstring& name)
{
	size_t dot = name.find_last_of(L'.');
	size_t sep = name.find_last_of(L"/\\");
	if( dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep) ){
		return name + L".mmts";
	}
	return name.substr(0, dot) + L".mmts";
}

//.mmtsの付随ファイルを消すための拡張子。".ts.err"などは".mmts.err"に読み替える
inline std::wstring ToMmtsRelatedExt(const std::wstring& ext)
{
	if( ext.size() > 4 && ext[0] == L'.' && (ext[1] == L't' || ext[1] == L'T') &&
	    (ext[2] == L's' || ext[2] == L'S') && ext[3] == L'.' ){
		return L".mmts" + ext.substr(3);
	}
	return ext;
}

inline bool IsMmtsFilePath(const std::wstring& path)
{
	static const wchar_t ext[] = L".mmts";
	if( path.size() < 5 ){
		return false;
	}
	for( int i = 0; i < 5; i++ ){
		wchar_t c = path[path.size() - 5 + i];
		if( (c >= L'A' && c <= L'Z' ? c - L'A' + L'a' : c) != ext[i] ){
			return false;
		}
	}
	return true;
}

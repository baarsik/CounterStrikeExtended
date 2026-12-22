#include "HLTV/Core/NetSocket.h"
#include "HLTV/Core/Network.h"
#include "HLTV/common/Bitbuffer.h"
#include "HLTV/common/NetAddress.h"
#include "HLTV/common/NetPacket.h"
#include "HLTV/common/INetChannel.h"
#include "HLTV/common/random.h"
#include "common/ObjectList.h"
#include "common/port.h"
#include "common/IBaseSystem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <algorithm>
#include <cstring>
#include <iterator>
#include <memory>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <climits>
#include "common/legacy_text_to_integer.h"

namespace {

constexpr unsigned int DefaultMulticastTtl = 32;
constexpr unsigned int MaximumMulticastTtl = 255;

int NativeTransferCount(ssize_t count) {
    if (count == -1) {
        return -1;
    }
    if (count < 0 || count > INT_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    return static_cast<int>(count);
}

}
#endif

#ifdef _WIN32
#define SOCKET_WOULD_BLOCK				WSAEWOULDBLOCK
#define SOCKET_CONNECTION_RESET			WSAECONNRESET
#define SOCKET_CONNECTION_REFUSED		WSAECONNREFUSED
#define SOCKET_ADDRESS_UNAVAILABLE		WSAEADDRNOTAVAIL
#define SOCKET_MESSAGE_TOO_LARGE		WSAEMSGSIZE
#define SOCKET_FAMILY_UNSUPPORTED		WSAEAFNOSUPPORT
#else
#define SOCKET_WOULD_BLOCK				EWOULDBLOCK
#define SOCKET_CONNECTION_RESET			ECONNRESET
#define SOCKET_CONNECTION_REFUSED		ECONNREFUSED
#define SOCKET_ADDRESS_UNAVAILABLE		EADDRNOTAVAIL
#define SOCKET_MESSAGE_TOO_LARGE		EMSGSIZE
#define SOCKET_FAMILY_UNSUPPORTED		EAFNOSUPPORT
#endif

#ifndef MIN_ROUTEABLE_PACKET
#define MIN_ROUTEABLE_PACKET	16
#endif

#ifndef MAX_ROUTEABLE_PACKET
#define MAX_ROUTEABLE_PACKET	1400
#endif

#ifdef _WIN32
#define SOCKET_IP_MULTICAST_TTL			3
#define SOCKET_IP_ADD_MEMBERSHIP		5
#define SOCKET_IP_DROP_MEMBERSHIP		6
#else
#define SOCKET_IP_MULTICAST_TTL			IP_MULTICAST_TTL
#define SOCKET_IP_ADD_MEMBERSHIP		IP_ADD_MEMBERSHIP
#define SOCKET_IP_DROP_MEMBERSHIP		IP_DROP_MEMBERSHIP
#endif

namespace {

// SPLITPACKET::packetID holds the piece's index above the number of pieces.
constexpr int SplitCountMask = 0x0F;
constexpr int SplitNumberShift = 4;
constexpr int NoSplitSequence = -1;
// Every datagram starts with a four-byte sequence or marker.
constexpr int MinimumDatagramBytes = 4;
// The proxy handles a few dozen out-of-band packets per frame; a longer queue only delays the rest.
constexpr int MaximumQueuedPackets = 1024;
// Leaves the rest of a flood in the system's socket buffer until the next frame.
constexpr int MaximumDatagramsPerFrame = 4096;

}

NetSocket::SplitAssembly::SplitAssembly() {
    sender.Clear();
    std::memset(&packet, 0, sizeof(packet));
    Restart(&sender);
}

void NetSocket::SplitAssembly::Restart(NetAddress* newSender) {
    if (newSender != &sender) {
        sender.FromNetAddress(newSender);
    }
    packet.currentSequence = NoSplitSequence;
    std::fill(std::begin(receivedSequence), std::end(receivedSequence), NoSplitSequence);
}

NetSocket::NetSocket()
{
}

NetSocket::~NetSocket()
{
}

bool NetSocket::AddChannel( INetChannel* channel )
{
	return m_Channels.AddTail( channel );
}

bool NetSocket::RemoveChannel( INetChannel* channel )
{
    if (channel != NULL) {
        const auto sentByChannel = [channel](const std::unique_ptr<SplitAssembly>& assembly) {
            return assembly->sender.Equal(channel->GetTargetAddress());
        };
        m_ChannelSplits.erase(std::remove_if(m_ChannelSplits.begin(), m_ChannelSplits.end(), sentByChannel),
            m_ChannelSplits.end());
    }
	return m_Channels.Remove( channel );
}

INetwork* NetSocket::GetNetwork()
{
	return m_Network;
}

int NetSocket::GetPort()
{
	return m_Port;
}

void NetSocket::GetFlowStats( float* avgInKBSec, float* avgOutKBSec )
{
	*avgInKBSec = m_AvgBytesIn * ( 1.0f / 1024.0f );
	*avgOutKBSec = m_AvgBytesOut * ( 1.0f / 1024.0f );
}

NetPacket* NetSocket::ReceivePacket()
{
	return (NetPacket*)m_IncomingPackets.RemoveTail();
}

void NetSocket::FreePacket( NetPacket* packet )
{
	if ( packet != NULL )
	{
		packet->data.Free();
		delete packet;
	}
}

void NetSocket::AddPacket( NetPacket* packet )
{
	NetPacket* newpacket;

	if ( !packet->connectionless )
	{
		m_System->DPrintf( "WARNING! NetSocket::AddPacket: only connectionless packets accepted.\n" );
		return;
	}

	newpacket = new NetPacket;
	newpacket->time = packet->time;
	newpacket->address.FromNetAddress( &packet->address );
	newpacket->connectionless = true;
	newpacket->seqnr = (unsigned int)-1;
	newpacket->data.Resize( packet->data.maxSize );
	newpacket->data.WriteBuf( packet->data.data, packet->data.maxSize );
	newpacket->data.Reset();
    QueuePacket(newpacket);
}

bool NetSocket::QueuePacket(NetPacket* packet) {
    if (m_IncomingPackets.CountElements() >= MaximumQueuedPackets) {
        FreePacket(packet);
        return false;
    }
    return m_IncomingPackets.AddHead(packet);
}

INetChannel* NetSocket::FindChannel(NetAddress* address) {
    for (auto* channel = static_cast<INetChannel*>(m_Channels.GetFirst()); channel != NULL;
        channel = static_cast<INetChannel*>(m_Channels.GetNext())) {
        if (address->Equal(channel->GetTargetAddress())) {
            return channel;
        }
    }
    return NULL;
}

// Keeps a stranger's pieces away from the message a connected peer is sending.
NetSocket::SplitAssembly* NetSocket::FindSplitAssembly(NetAddress* from) {
    if (FindChannel(from) == NULL) {
        if (!m_SharedSplit.sender.Equal(from)) {
            m_SharedSplit.Restart(from);
        }
        return &m_SharedSplit;
    }
    for (const std::unique_ptr<SplitAssembly>& assembly : m_ChannelSplits) {
        if (assembly->sender.Equal(from)) {
            return assembly.get();
        }
    }
    m_ChannelSplits.push_back(std::make_unique<SplitAssembly>());
    m_ChannelSplits.back()->Restart(from);
    return m_ChannelSplits.back().get();
}

int NetSocket::DrainChannels()
{
	int count;
	INetChannel* channel;

	channel = (INetChannel*)m_Channels.GetFirst();

	if ( channel == NULL )
	{
		return 0;
	}

	count = 0;

	do
	{
		while ( !channel->IsReadyToSend() || !channel->KeepAlive() || !channel->IsConnected() )
		{
			channel = (INetChannel*)m_Channels.GetNext();

			if ( channel == NULL )
			{
				return count;
			}
		}

		count++;
		channel->TransmitOutgoing();
		channel = (INetChannel*)m_Channels.GetNext();
	}
	while ( channel != NULL );

	return count;
}

int NetSocket::DispatchIncoming()
{
	int count;
	int length;
	NetAddress from;
	INetChannel* channel;
	NetPacket* packet;

	count = 0;

    for (int datagram = 0; datagram < MaximumDatagramsPerFrame; ++datagram) {
        length = ReceivePacketIntern(&from);
        if (length == 0) {
            if (m_DatagramDropped) {
                continue;
            }
            break;
        }

        channel = FindChannel(&from);
        if (channel != NULL) {
            channel->ProcessIncoming(m_Buffer, length);
        }

		if ( channel == NULL && *(int*)m_Buffer == -1 )
		{
			length -= 4;
			packet = new NetPacket;
			packet->time = m_System->GetTime();
			packet->address.FromNetAddress( &from );
			packet->connectionless = true;
			packet->seqnr = (unsigned int)-1;
			packet->data.Resize( length );
			packet->data.WriteBuf( &m_Buffer[4], length );
			packet->data.Reset();
            QueuePacket(packet);
		}

		count++;
	}

	return count;
}

// Returns the length of a completed message in pData, or 0 while pieces are missing.
int NetSocket::GetLong(unsigned char* pData, int size, NetAddress* from) {
    constexpr int SplitSize = MAX_ROUTEABLE_PACKET - static_cast<int>(sizeof(SPLITPACKET));
    const auto* header = reinterpret_cast<const SPLITPACKET*>(pData);
    const int packetNumber = header->packetID >> SplitNumberShift;
    const int packetCount = header->packetID & SplitCountMask;
    const int sequenceNumber = header->sequenceNumber;
    const int payload = size - static_cast<int>(sizeof(SPLITPACKET));
    const int offset = SplitSize * packetNumber;

    if (packetCount > MaximumSplitPackets || packetNumber >= packetCount) {
        m_System->DPrintf("Malformed packet number (%i)\n", packetNumber);
        return 0;
    }

    SplitAssembly* assembly = FindSplitAssembly(from);
    LONGPACKET& message = assembly->packet;
    if (payload < 0 || offset + payload > static_cast<int>(sizeof(message.buffer))) {
        m_System->DPrintf("WARNING! NetSocket::GetLong: Split packet too large! %d bytes\n", offset + payload);
        return 0;
    }

    if (message.currentSequence == NoSplitSequence || sequenceNumber != message.currentSequence) {
        message.currentSequence = sequenceNumber;
        message.splitCount = packetCount;
        message.totalSize = 0;
    }

    if (sequenceNumber == assembly->receivedSequence[packetNumber]) {
        m_System->DPrintf("NetSocket::GetLong: Ignoring duplicated split packet %i of %i ( %i bytes )\n",
            packetNumber + 1, packetCount, payload);
    } else {
        if (packetNumber == packetCount - 1) {
            message.totalSize = payload + offset;
        }

        message.splitCount--;
        assembly->receivedSequence[packetNumber] = sequenceNumber;
    }

    std::memcpy(message.buffer + offset, pData + sizeof(SPLITPACKET), static_cast<std::size_t>(payload));

    if (message.splitCount > 0) {
        return 0;
    }

    message.currentSequence = NoSplitSequence;
    if (message.totalSize < MinimumDatagramBytes) {
        m_System->DPrintf("WARNING! NetSocket::GetLong: Split packet too small! %d bytes\n", message.totalSize);
        return 0;
    }

    std::memcpy(pData, message.buffer, static_cast<std::size_t>(message.totalSize));
    return message.totalSize;
}

int NetSocket::ReceivePacketIntern( NetAddress* fromHost )
{
	sockaddr from;
#ifdef _WIN32
	int fromlen;
#else
    socklen_t fromlen;
#endif
	int ret;
	int err;

    m_DatagramDropped = false;
#ifdef _WIN32
	fromlen = (int)sizeof( from );
	ret = recvfrom( m_Socket, (char*)m_Buffer, sizeof( m_Buffer ), 0, &from, &fromlen );
#else
    fromlen = static_cast<socklen_t>(sizeof(from));
    ret = NativeTransferCount(recvfrom(m_Socket, m_Buffer, sizeof(m_Buffer), 0, &from, &fromlen));
#endif

	if ( ret == -1 )
	{
		err = m_Network->GetLastErrorCode();
        // These report one datagram; anything else ends this frame's reads.
        m_DatagramDropped = err == SOCKET_CONNECTION_RESET || err == SOCKET_CONNECTION_REFUSED
            || err == SOCKET_MESSAGE_TOO_LARGE;

		if ( err != SOCKET_CONNECTION_RESET && err != SOCKET_WOULD_BLOCK && err != SOCKET_CONNECTION_REFUSED )
		{
			if ( err == SOCKET_MESSAGE_TOO_LARGE )
			{
				m_System->DPrintf( "WARNING! NetSocket::ReceivePacket: Ignoring oversized network message\n" );
			}
			else
			{
				m_System->DPrintf( "WARNING! NetSocket::ReceivePacket: %s %d %i\n",
						m_Network->GetErrorText( err ), err, errno );
				perror( "err" );
			}
		}

		return 0;
	}

    m_DatagramDropped = true;
    fromHost->FromSockadr(&from);

	if ( ret == 0 || m_Network->m_FakeLoss > RandomFloat( 0.0f, 1.0f ) )
	{
		return 0;
	}

	if ( ret <= 3 )
	{
		m_System->DPrintf( "WARNING! NetSocket::ReceivePacket: Ignoring undersized network message\n" );
		return 0;
	}

	if ( ret == (int)sizeof( m_Buffer ) )
	{
		m_System->DPrintf( "WARNING! NetSocket::ReceivePacket: Oversize packet from %s\n", fromHost->ToString() );
		return 0;
	}

	if ( *(int*)m_Buffer == -2 )
	{
		if ( ret <= 8 )
		{
			m_System->DPrintf( "Invalid split packet length %i\n", ret );
			return 0;
		}

		ret = GetLong( m_Buffer, ret, fromHost );
	}

    m_DatagramDropped = ret == 0;
	m_BytesIn += ret + 28;
	return ret;
}

void NetSocket::UpdateStats( double time )
{
	float timeDiff;
	int bytesIn;
	int bytesOut;

	timeDiff = (float)( time - m_LastUpdateTime );

	if ( timeDiff <= 0.0f )
	{
		return;
	}

	bytesIn = m_BytesIn;
	m_BytesIn = 0;
	m_AvgBytesIn = ( (float)bytesIn / timeDiff ) * 0.3333333f + m_AvgBytesIn * 0.6666667f;

	bytesOut = m_BytesOut;
	m_BytesOut = 0;
	m_AvgBytesOut = ( (float)bytesOut / timeDiff ) * 0.3333333f + m_AvgBytesOut * 0.6666667f;

	m_LastUpdateTime = time;
}

int NetSocket::SendLong( const char* pData, int len, int flags, const sockaddr* to, int tolen )
{
	unsigned char packet[MAX_ROUTEABLE_PACKET];
	SPLITPACKET* header;
	const char* pPacket;
	int sequence;
	int splitSize;
	int packetCount;
	int packetNumber;
	int totalSent;
	int size;
	int ret;

	sequence = (int)( (unsigned int)netSplitSequenceNumber + 1u );

	if ( sequence < 0 )
	{
		sequence = 1;
	}

	netSplitSequenceNumber = sequence;

	header = (SPLITPACKET*)packet;
	header->netID = -2;
	header->sequenceNumber = sequence;

	if ( len <= 0 )
	{
		return 0;
	}

	splitSize = MAX_ROUTEABLE_PACKET - (int)sizeof( SPLITPACKET );
	packetCount = ( len + splitSize - 1 ) / splitSize;
	totalSent = 0;
	packetNumber = 0;
	pPacket = pData;

	while ( len > 0 )
	{
		size = std::min( len, splitSize );
		header->packetID = (unsigned char)( ( packetNumber << 4 ) + packetCount );
		memcpy( packet + sizeof( SPLITPACKET ), pPacket, size );

#ifdef _WIN32
		ret = sendto( m_Socket, (const char*)packet, size + (int)sizeof( SPLITPACKET ), flags, to, tolen );
#else
        ret = NativeTransferCount(sendto(m_Socket, packet, static_cast<std::size_t>(size) + sizeof(SPLITPACKET),
            flags, to, static_cast<socklen_t>(tolen)));
#endif

		if ( ret < 0 )
		{
			return ret;
		}

		if ( size <= ret )
		{
			totalSent += size;
		}

		len -= size;
		pPacket += splitSize;
		packetNumber++;
	}

	return totalSent;
}

int NetSocket::SendShort( const char* pData, int len, int flags, const sockaddr* to, int tolen )
{
	char packet[MIN_ROUTEABLE_PACKET];

	if ( len > MIN_ROUTEABLE_PACKET )
	{
		m_System->DPrintf( "WARNING! NetSocket::SendShort: length > MIN_ROUTEABLE_PACKET.\n" );
		return 0;
	}

	memcpy( packet, pData, len );
	memset( packet + len, 0, MIN_ROUTEABLE_PACKET - len );
#ifdef _WIN32
	return sendto( m_Socket, packet, MIN_ROUTEABLE_PACKET, flags, to, tolen );
#else
    return NativeTransferCount(sendto(m_Socket, packet, MIN_ROUTEABLE_PACKET, flags, to,
        static_cast<socklen_t>(tolen)));
#endif
}

bool NetSocket::SendPacket( NetAddress* to, const void* data, int length )
{
	sockaddr addr;
	int ret;
	int err;

	if ( m_Network->m_FakeLoss != 0.0f && m_Network->m_FakeLoss > RandomFloat( 0.0f, 1.0f ) )
	{
		return true;
	}

	if ( length <= 0 || to == NULL || data == NULL )
	{
		return false;
	}

	to->ToSockadr( &addr );

	if ( length > MAX_ROUTEABLE_PACKET )
	{
		ret = SendLong( (const char*)data, length, 0, &addr, (int)sizeof( addr ) );
	}
	else if ( length >= MIN_ROUTEABLE_PACKET )
	{
#ifdef _WIN32
		ret = sendto( m_Socket, (const char*)data, length, 0, &addr, (int)sizeof( addr ) );
#else
        ret = NativeTransferCount(sendto(m_Socket, data, static_cast<std::size_t>(length), 0, &addr, sizeof(addr)));
#endif
	}
	else
	{
		ret = SendShort( (const char*)data, length, 0, &addr, (int)sizeof( addr ) );
	}

	if ( ret == -1 )
	{
		err = m_Network->GetLastErrorCode();

		if ( err == SOCKET_WOULD_BLOCK || err == SOCKET_ADDRESS_UNAVAILABLE
				|| err == SOCKET_CONNECTION_RESET || err == SOCKET_CONNECTION_REFUSED )
		{
			return true;
		}

		m_System->DPrintf( "WARNING! NetSocket::SendPacket: %s\n", m_Network->GetErrorText( err ) );
		return false;
	}

	m_BytesOut += ret + 28;
	return true;
}

bool NetSocket::SendPacket( NetPacket* packet )
{
	int length;
	unsigned char* data;

	length = packet->data.CurrentSize();
	data = packet->data.data;
	return SendPacket( &packet->address, data, length );
}

void NetSocket::OutOfBandPrintf( NetAddress* to, const char* format, ... )
{
	char string[4037];
	va_list argptr;

	*(int*)string = -1;

	va_start( argptr, format );
	vsnprintf( string + 4, sizeof( string ) - 4, format, argptr );
	va_end( argptr );

	SendPacket( to, string, (int)strlen( string ) + 1 );
}

void NetSocket::Flush()
{
	NetPacket* in;
	sockaddr from;
#ifdef _WIN32
	int fromlen;
#else
    socklen_t fromlen;
#endif

	while ( ( in = (NetPacket*)m_IncomingPackets.RemoveTail() ) != NULL )
	{
		in->data.Free();
		delete in;
	}

#ifdef _WIN32
	if ( m_Socket != 0 )
	{
#else
    if (m_Socket >= 0) {
#endif
#ifdef _WIN32
		fromlen = (int)sizeof( from );
		while ( recvfrom( m_Socket, (char*)m_Buffer, sizeof( m_Buffer ), 0, &from, &fromlen ) > 0 )
#else
        fromlen = static_cast<socklen_t>(sizeof(from));
        while (recvfrom(m_Socket, m_Buffer, sizeof(m_Buffer), 0, &from, &fromlen) > 0)
#endif
		{
		}
	}
}

void NetSocket::Close()
{
	INetChannel* channel;

	while ( ( channel = (INetChannel*)m_Channels.RemoveHead() ) != NULL )
	{
		channel->Close();
	}
    m_ChannelSplits.clear();

	Flush();
#ifdef _WIN32
	m_Network->RemoveSocket( this );
	shutdown( m_Socket, SD_BOTH );
	closesocket( m_Socket );
#else
    if (m_Network != nullptr && m_Network->m_Sockets.Contains(this)) {
        m_Network->RemoveSocket(this);
    }
    if (m_Socket >= 0) {
        const int ownedSocket = m_Socket;
        m_Socket = -1;
        shutdown(ownedSocket, SHUT_RDWR);
        close(ownedSocket);
    }
#endif
}

bool NetSocket::JoinGroup( NetAddress* group )
{
	ip_mreq mreq;
	int err;

	mreq.imr_multiaddr.s_addr = *(unsigned int*)group->m_IP;
	mreq.imr_interface.s_addr = INADDR_ANY;

	err = setsockopt( m_Socket, IPPROTO_IP, SOCKET_IP_ADD_MEMBERSHIP, (char*)&mreq, sizeof( mreq ) );

	if ( err == -1 )
	{
		err = m_Network->GetLastErrorCode();

		if ( err != SOCKET_FAMILY_UNSUPPORTED )
		{
			m_System->DPrintf( "WARNING! NetSocket::JoinGroup: IP_ADD_MEMBERSHIP: %s\n",
					m_Network->GetErrorText( err ) );
		}

		return false;
	}

	return true;
}

bool NetSocket::LeaveGroup( NetAddress* group )
{
	ip_mreq mreq;
	int err;

	mreq.imr_multiaddr.s_addr = *(unsigned int*)group->m_IP;
	mreq.imr_interface.s_addr = INADDR_ANY;

	err = setsockopt( m_Socket, IPPROTO_IP, SOCKET_IP_DROP_MEMBERSHIP, (char*)&mreq, sizeof( mreq ) );

	if ( err == -1 )
	{
		err = m_Network->GetLastErrorCode();

		if ( err != SOCKET_FAMILY_UNSUPPORTED )
		{
			m_System->DPrintf( "WARNING! NetSocket::LeaveGroup: IP_DROP_MEMBERSHIP: %s\n",
					m_Network->GetErrorText( err ) );
		}

		return false;
	}

	return true;
}

bool NetSocket::Create( Network* network, int port, bool reuse, bool loopback )
{
#ifdef _WIN32
	u_long i;
#else
	unsigned int i;
    if (m_Socket >= 0) {
        errno = EALREADY;
        return false;
    }
    const auto failCreate = [this]() {
        const int error = errno;
        if (m_Socket >= 0) {
            const int ownedSocket = m_Socket;
            m_Socket = -1;
            close(ownedSocket);
        }
        errno = error;
        return false;
    };
#endif
#ifdef _WIN32
	char reuseAddress;
#else
    int reuseAddress;
#endif
	const char* ttlparam;
	sockaddr_in address;

	(void)loopback;

	m_Network = network;
	m_System = network->m_System;
	i = 1;
	reuseAddress = 1;

	m_Channels.Init();
	memset( m_Buffer, 0, sizeof( m_Buffer ) );
    m_SharedSplit = SplitAssembly();
    m_ChannelSplits.clear();

	m_Socket = socket( AF_INET, SOCK_DGRAM, IPPROTO_UDP );

#ifdef _WIN32
	if ( m_Socket == INVALID_SOCKET
			|| ioctlsocket( m_Socket, FIONBIO, &i ) == SOCKET_ERROR
#else
	if ( m_Socket == -1
			|| ioctl( m_Socket, FIONBIO, &i ) == -1
#endif
			|| setsockopt( m_Socket, SOL_SOCKET, SO_BROADCAST, (const char*)&i, sizeof( i ) ) == -1
			|| ( reuse && setsockopt( m_Socket, SOL_SOCKET, SO_REUSEADDR,
					&reuseAddress, sizeof( reuseAddress ) ) == -1 ) )
	{
#ifdef _WIN32
		return false;
#else
        return failCreate();
#endif
	}

	if ( m_Network->m_IsMultihomed )
	{
		m_Network->GetLocalAddress()->ToSockadr( (sockaddr*)&address );
	}
	else
	{
		address.sin_addr.s_addr = INADDR_ANY;
	}

	address.sin_family = AF_INET;
	m_Port = port;
	address.sin_port = htons( (unsigned short)port );

	if ( bind( m_Socket, (const sockaddr*)&address, sizeof( address ) ) == -1 )
	{
#ifdef _WIN32
		closesocket( m_Socket );
		return false;
#else
        return failCreate();
#endif
	}

	ttlparam = m_System->CheckParam( "-multicastttl" );

	if ( ttlparam != NULL )
	{
#ifdef _WIN32
		i = (unsigned int)atoi( ttlparam );
#else
        i = static_cast<unsigned int>(CseLegacyAtoi(ttlparam));
#endif
	}
	else
	{
#ifdef _WIN32
		i = 32;
#else
        i = DefaultMulticastTtl;
#endif
	}

#ifdef _WIN32
	if ( setsockopt( m_Socket, IPPROTO_IP, SOCKET_IP_MULTICAST_TTL, (const char*)&i, sizeof( i ) ) == -1 )
	{
		return false;
	}
#else
    if (i > MaximumMulticastTtl) {
        errno = EINVAL;
        return failCreate();
    }
    const unsigned char multicastTtl = static_cast<unsigned char>(i);
    if (setsockopt(m_Socket, IPPROTO_IP, SOCKET_IP_MULTICAST_TTL, &multicastTtl, sizeof(multicastTtl)) == -1) {
        return failCreate();
    }
#endif

	m_BytesOut = 0;
	m_BytesIn = 0;
	m_LastUpdateTime = 0.0;
	m_AvgBytesOut = 0.0f;
	m_AvgBytesIn = 0.0f;
	return true;
}

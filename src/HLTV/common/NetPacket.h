#ifndef NETPACKET_H
#define NETPACKET_H

#include "NetAddress.h"
#include "Bitbuffer.h"

class NetPacket
{
public:
	NetAddress		address;
	BitBuffer		data;

	double			time = 0.0;
	bool			connectionless = false;
	unsigned int	seqnr = 0;
	bool			hasReliableData = false;
};

#endif

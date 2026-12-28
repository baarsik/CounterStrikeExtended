#include "net.h"
#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "host.h"
#include "sys.h"
#include "mem.h"
#include "filesystem.h"
#include <bzlib.h>
#include "client.h"
#include "server.h"
#include "protocol.h"
#include "engine_apiproxy.h"
#include "cmd.h"
#include "download_name_folding.h"
#include "net_chan_fragments.h"

#include <climits>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#define NET_MAX_MESSAGE 6037
#define UDP_HEADER_SIZE 28

#define NETCHAN_RELIABLE_BIT ( 1u << 31 )
#define NETCHAN_FRAGMENT_BIT ( 1u << 30 )

#define MAX_RELIABLE_FRAG_PAYLOAD 1200

static_assert(netchan_fragments::StreamCount == MAX_STREAMS, "fragment validation must cover every stream");
static_assert(netchan_fragments::MaxWaitingFiles >= 2 * MAX_RESOURCES, "a client can request the whole resource list");
static_assert(MAX_PATH <= netchan_fragments::FilenameBytes, "file header limits must cover the filename buffer");

extern cvar_t sv_lan;
extern cvar_t sv_lan_rate;

int net_drop;
char gDownloadFile[DOWNLOAD_FILENAME_BYTES];

cvar_t net_log = { "net_log", "0" };
cvar_t net_showpackets = { "net_showpackets", "0" };
cvar_t net_showdrop = { "net_showdrop", "0" };
cvar_t net_chokeloopback = { "net_chokeloop", "0" };
cvar_t net_drawslider = { "net_drawslider", "0" };
cvar_t sv_filetransfercompression = { "sv_filetransfercompression", "1" };
cvar_t sv_filetransfermaxsize = { "sv_filetransfermaxsize", "10485760" };

fragbuf_t* Netchan_FindBufferById( fragbuf_t** pplist, int id, qboolean allocate );
void Netchan_ClearFragbufs( fragbuf_t** ppbuf );
qboolean Netchan_Validate( netchan_t* chan, qboolean* frag_message, unsigned int* fragid, int* frag_offset,
	int* frag_length );
void Netchan_AddBufferToList( fragbuf_t** pplist, fragbuf_t* pbuf );
static bool Netchan_BuildFileFragments( netchan_t* chan, const char* filename, int chunksize, fragbufwaiting_t* wait );

// A requested file whose fragments are not built yet. It is linked in the waiting list by its first member, whose
// fragment count holds the marker below, and is followed by the terminated file name.
struct waitingfile_t
{
    fragbufwaiting_t wait;
    int chunksize; // Fragment size at the time of the request
};

constexpr int WAITING_FILE_FRAGMENT_COUNT = -1;

/*
===============
Netchan_CanPacket

Returns true if the bandwidth choke isn't active
================
*/
qboolean Netchan_CanPacket( netchan_t* chan )
{
	// Never choke loopback packets.
	if ( !net_chokeloopback.value && chan->remote_address.type == NA_LOOPBACK )
	{
		chan->cleartime = realtime;
		return TRUE;
	}

	return realtime > chan->cleartime;
}

/*
==============================
Netchan_IncomingReady

==============================
*/
qboolean Netchan_IncomingReady( netchan_t* chan )
{
	int i;

	for ( i = 0; i < MAX_STREAMS; i++ )
	{
		if ( chan->incomingready[i] )
			return TRUE;
	}

	return FALSE;
}

/*
==============================
Netchan_UnlinkFragment

==============================
*/
void Netchan_UnlinkFragment( fragbuf_t* buf, fragbuf_t** list )
{
	fragbuf_t* search;

	if ( !list )
	{
		Con_Printf( "Netchan_UnlinkFragment:  Asked to unlink fragment from empty list, ignored\n" );
		return;
	}

	// At head of list
	if ( buf == *list )
	{
		// Remove first element
		*list = buf->next;
		Mem_Free( buf );
		return;
	}

	search = *list;
	while ( search->next )
	{
		if ( search->next == buf )
		{
			search->next = buf->next;
			Mem_Free( buf );
			return;
		}
		search = search->next;
	}

	Con_Printf( "Netchan_UnlinkFragment:  Couldn't find fragment\n" );
}

/*
==============================
Netchan_UpdateFlow

==============================
*/
void Netchan_UpdateFlow( netchan_t* chan )
{
	int i, j;
	int start;
	int bytes;
	float faccumulatedtime;
	float kbps;
	flow_t* pflow;
	flowstats_t *pprev, *pstat;

	if ( !chan )
		return;

	bytes = 0;
	faccumulatedtime = 0.0f;

	for ( i = 0; i < MAX_FLOWS; i++ )
	{
		pflow = &chan->flow[i];
		if ( realtime - pflow->nextcompute < 0.1 )
			continue;

		pflow->nextcompute = realtime + 0.1;

		start = pflow->current - 1;
		pprev = &pflow->stats[start & ( MAX_LATENT - 1 )];
		for ( j = 0; j < MAX_LATENT / 2 - 1; j++ )
		{
			// Most recent message then backward from there
			pstat = &pflow->stats[( start - 1 - j ) & ( MAX_LATENT - 1 )];
			bytes += pstat->size;
			faccumulatedtime = (float)( faccumulatedtime + ( pprev->time - pstat->time ) );
			pprev = pstat;
		}

		kbps = 0.0f;
		if ( faccumulatedtime )
			kbps = (float)bytes / faccumulatedtime / 1024.0f;

		pflow->kbytespersec = kbps;
		pflow->avgkbytespersec = (float)( pflow->avgkbytespersec * ( 2.0 / 3.0 ) + kbps * ( 1.0 - 2.0 / 3.0 ) );
	}
}

// Tells the client that a requested file will not arrive, so that it does not wait for it. Returns false if the
// reliable buffer has no room.
static bool Netchan_ReportFailedTransfer( netchan_t* chan, const char* filename )
{
    if ( chan == &cls.netchan )
    {
        return true;
    }

    const int replyBytes = static_cast<int>( sizeof( byte ) + strlen( filename ) + 1 );
    if ( !SZ_HasSpace( &chan->message, replyBytes ) )
    {
        return false;
    }

    MSG_WriteByte( &chan->message, svc_filetxferfailed );
    MSG_WriteString( &chan->message, filename );
    return true;
}

// Appends the file data of a fragment to its message. Returns false if the data cannot be read completely.
static bool Netchan_ReadFileFragment( fragbuf_t* pbuf )
{
    if ( pbuf->size == 0 )
    {
        return true;
    }

    char compressedfilename[MAX_PATH];
    const char* filename = pbuf->filename;
    if ( pbuf->iscompressed )
    {
        snprintf( compressedfilename, sizeof( compressedfilename ), "%s.ztmp", pbuf->filename );
        filename = compressedfilename;
    }

    FileHandle_t hfile = FS_Open( filename, "rb" );
    if ( !hfile )
    {
        return false;
    }

    FS_Seek( hfile, pbuf->foffset, FILESYSTEM_SEEK_HEAD );
    const int bytesRead =
        FS_Read( pbuf->frag_message.data + pbuf->frag_message.cursize, pbuf->size, 1, hfile );
    FS_Close( hfile );
    if ( bytesRead != pbuf->size )
    {
        return false;
    }

    pbuf->frag_message.cursize += pbuf->size;
    return true;
}

/*
===============
Netchan_Transmit

tries to send an unreliable message to a connection, and handles the
transmition / retransmition of the reliable messages.

A 0 length will still generate a packet and deal with the reliable messages.
================
*/
void Netchan_Transmit( netchan_t* chan, int length, byte* data )
{
	sizebuf_t send;
	byte send_buf[NET_MAX_MESSAGE];
	qboolean send_reliable;
	qboolean send_resending;
	qboolean send_reliable_fragment;
	qboolean send_normal;
	qboolean send_frag[MAX_STREAMS];
	qboolean have_frag;
	unsigned int w1, w2;
	int i, j;
	int size;
	int maxsize;
	float fRate;
	float time;
	fragbuf_t* pbuf;
	flow_t* pflow;
	flowstats_t* pstats;

	send.buffername = "Netchan_Transmit";
	send.data = send_buf;
	send.maxsize = sizeof( send_buf );
	send.cursize = 0;
	send.flags = 0;

	// check for message overflow
	if ( chan->message.flags & FSB_OVERFLOWED )
	{
		Con_Printf( "%s:Outgoing message overflow\n", NET_AdrToString( chan->remote_address ) );
		return;
	}

	// if the remote side dropped the last reliable message, resend it
	send_resending = FALSE;
	if ( chan->incoming_acknowledged > chan->last_reliable_sequence
		 && chan->incoming_reliable_acknowledged != chan->reliable_sequence )
		send_resending = TRUE;

	send_reliable = send_resending;

	// if the reliable transmit buffer is empty, copy the current message out
	if ( !chan->reliable_length )
	{
		Netchan_FragSend( chan );

		send_normal = chan->message.cursize != 0;
		for ( i = 0; i < MAX_STREAMS; i++ )
			send_frag[i] = chan->fragbufs[i] != NULL;

		// Stall reliable payloads if sending from frag buffer
		if ( send_normal && send_frag[FRAG_NORMAL_STREAM] )
		{
			send_normal = FALSE;

			// If the reliable buffer has gotten too big, queue it at the end of everything and clear out buffer
			if ( chan->message.cursize > MAX_RELIABLE_FRAG_PAYLOAD )
			{
				Netchan_CreateFragments( chan != &cls.netchan, chan, &chan->message );
				chan->message.cursize = 0;
			}
		}

		// Startpos will be zero if there is no regular payload
		have_frag = FALSE;
		for ( i = 0; i < MAX_STREAMS; i++ )
		{
			chan->frag_startpos[i] = 0;
			chan->reliable_fragment[i] = FALSE;
			chan->reliable_fragid[i] = 0;
			chan->frag_length[i] = 0;

			if ( send_frag[i] )
				have_frag = TRUE;
		}

		if ( send_normal || have_frag )
		{
			chan->reliable_sequence ^= 1;
			send_reliable = TRUE;
		}

		if ( send_normal )
		{
			Q_memcpy( chan->reliable_buf, chan->message_buf, chan->message.cursize );
			chan->reliable_length = chan->message.cursize;
			chan->message.cursize = 0;

			for ( i = 0; i < MAX_STREAMS; i++ )
				chan->frag_startpos[i] = (short)chan->reliable_length;
		}

        bool transferFailed = false;
		for ( i = 0; i < MAX_STREAMS; i++ )
		{
			pbuf = chan->fragbufs[i];
			if ( !pbuf || !send_frag[i] )
				continue;

			size = pbuf->frag_message.cursize;
			if ( pbuf->isfile && !pbuf->isbuffer )
				size = pbuf->size;

			if ( size + chan->reliable_length >= MAX_RELIABLE_FRAG_PAYLOAD )
				continue;

            if ( pbuf->isfile && !pbuf->isbuffer && !Netchan_ReadFileFragment( pbuf ) )
            {
                // The file changed or vanished during the transfer.
                Con_Printf( "Warning:  Unable to read %s, transfer stopped\n", pbuf->filename );
                Netchan_ReportFailedTransfer( chan, pbuf->filename );
                Netchan_ClearFragbufs( &chan->fragbufs[i] );
                transferFailed = true;
                continue;
            }

			chan->reliable_fragid[i] = ( (unsigned int)pbuf->bufferid << 16 ) | (unsigned short)chan->fragbufcount[i];

			Q_memcpy( chan->reliable_buf + chan->reliable_length, pbuf->frag_message.data,
				pbuf->frag_message.cursize );
			chan->reliable_length += pbuf->frag_message.cursize;
			chan->frag_length[i] = (short)pbuf->frag_message.cursize;

			Netchan_UnlinkFragment( pbuf, &chan->fragbufs[i] );
			chan->reliable_fragment[i] = TRUE;

			// Offset the rest of the starting positions
			for ( j = i + 1; j < MAX_STREAMS; j++ )
				chan->frag_startpos[j] += chan->frag_length[i];
		}

        if ( transferFailed && !chan->reliable_length )
        {
            // The stopped transfer was the only reliable payload. An empty reliable packet would not be kept until it
            // is acknowledged, so send none and take back the sequence bit.
            chan->reliable_sequence ^= 1;
            send_reliable = send_resending;
        }
	}

	// Prepare the packet header
	w1 = chan->outgoing_sequence;
	if ( send_reliable )
		w1 |= NETCHAN_RELIABLE_BIT;

	w2 = chan->incoming_sequence | ( (unsigned int)chan->incoming_reliable_sequence << 31 );

	send_reliable_fragment = FALSE;
	for ( i = 0; i < MAX_STREAMS; i++ )
	{
		if ( chan->reliable_fragment[i] )
			send_reliable_fragment = TRUE;
	}

	if ( send_reliable && send_reliable_fragment )
		w1 |= NETCHAN_FRAGMENT_BIT;

	chan->outgoing_sequence++;

	MSG_WriteLong( &send, w1 );
	MSG_WriteLong( &send, w2 );

	// copy the reliable message to the packet first
	if ( send_reliable )
	{
		if ( send_reliable_fragment )
		{
			for ( i = 0; i < MAX_STREAMS; i++ )
			{
				if ( chan->reliable_fragment[i] )
				{
					MSG_WriteByte( &send, 1 );
					MSG_WriteLong( &send, chan->reliable_fragid[i] );
					MSG_WriteShort( &send, chan->frag_startpos[i] );
					MSG_WriteShort( &send, chan->frag_length[i] );
				}
				else
					MSG_WriteByte( &send, 0 );
			}
		}

		SZ_Write( &send, chan->reliable_buf, chan->reliable_length );
		chan->last_reliable_sequence = chan->outgoing_sequence - 1;
	}

	// Is there room for the unreliable payload?
	maxsize = send_resending ? FRAGMENT_SIZE : send.maxsize;
// add the unreliable part if space is available
	if ( maxsize - send.cursize >= length )
		SZ_Write( &send, data, length );
	else
		Con_DPrintf( "Netchan_Transmit:  Unreliable would overfow, ignoring\n" );

	// Deal with packets that are too small for some networks
	while ( send.cursize < 16 )
		MSG_WriteByte( &send, clc_nop );

	pflow = &chan->flow[FLOW_OUTGOING];
	pstats = &pflow->stats[pflow->current & ( MAX_LATENT - 1 )];
	pstats->size = send.cursize + UDP_HEADER_SIZE;
	pstats->time = realtime;
	pflow->current++;
	Netchan_UpdateFlow( chan );

	if ( !cls.demoplayback )
	{
		COM_Munge2( send.data + 8, send.cursize - 8, (byte)( chan->outgoing_sequence - 1 ) );

		if ( g_modfuncs.m_pfnProcessOutgoingNet )
			g_modfuncs.m_pfnProcessOutgoingNet( chan, &send );

		NET_SendPacket( chan->sock, send.cursize, send.data, chan->remote_address );
	}

	if ( sv.active && sv_lan.value && sv_lan_rate.value > 1000.0f )
		fRate = 1.0f / sv_lan_rate.value;
	else
		fRate = (float)( 1.0 / chan->rate );

	if ( realtime > chan->cleartime )
		chan->cleartime = realtime;

	chan->cleartime += (float)( send.cursize + UDP_HEADER_SIZE ) * fRate;

	if ( net_showpackets.value && net_showpackets.value != 2.0f )
	{
		time = (float)( chan == &cls.netchan ? cl.time : sv.time );
		Con_Printf( " %c --> sz=%i seq=%i ack=%i rel=%i tm=%f\n", chan == &cls.netchan ? 'c' : 's', send.cursize,
			chan->outgoing_sequence - 1, chan->incoming_sequence, send_reliable, time );
	}
}

/*
==============================
Netchan_ClearFragbufs

==============================
*/
void Netchan_ClearFragbufs( fragbuf_t** ppbuf )
{
	fragbuf_t *buf, *n;

	if ( !ppbuf )
		return;

	// Throw away any that are sitting around
	buf = *ppbuf;
	while ( buf )
	{
		n = buf->next;
		Mem_Free( buf );
		buf = n;
	}

	*ppbuf = NULL;
}

/*
==============================
Netchan_ClearFragments

==============================
*/
void Netchan_ClearFragments( netchan_t* chan )
{
	fragbufwaiting_t *wait, *next;
	int i;

	for ( i = 0; i < MAX_STREAMS; i++ )
	{
		wait = chan->waitlist[i];
		while ( wait )
		{
			next = wait->next;
			Netchan_ClearFragbufs( &wait->fragbufs );
			Mem_Free( wait );
			wait = next;
		}
		chan->waitlist[i] = NULL;

		Netchan_ClearFragbufs( &chan->fragbufs[i] );
		Netchan_FlushIncoming( chan, i );
	}
}

/*
==============================
Netchan_Clear

==============================
*/
void Netchan_Clear( netchan_t* chan )
{
	int i;

	Netchan_ClearFragments( chan );

	if ( chan->reliable_length )
	{
		Con_DPrintf(
			"Netchan_Clear() : reliable length not 0, reliable_sequence: %d, incoming_reliable_acknowledged: %d\n",
			chan->reliable_length, chan->incoming_reliable_acknowledged );
		chan->reliable_length = 0;
		chan->reliable_sequence ^= 1;
	}

	chan->cleartime = 0.0;

	for ( i = 0; i < MAX_STREAMS; i++ )
	{
		chan->reliable_fragid[i] = 0;
		chan->reliable_fragment[i] = 0;
		chan->fragbufcount[i] = 0;
		chan->frag_startpos[i] = 0;
		chan->frag_length[i] = 0;
		chan->incomingready[i] = FALSE;
	}

	if ( chan->tempbuffer )
	{
		Mem_Free( chan->tempbuffer );
		chan->tempbuffer = NULL;
	}
	chan->tempbuffersize = 0;
}

void Netchan_CheckForCompletion( netchan_t* chan, int index, int intotalbuffers )
{
	int c;
	fragbuf_t* p;
	char adr[128];
	char cmd[32];

	p = chan->incomingbufs[index];
	if ( !p )
		return;

	c = 0;
	while ( p )
	{
		c++;

		if ( ( (unsigned int)p->bufferid >> 16 ) != (unsigned int)c && chan == &cls.netchan )
		{
			if ( chan->sock == NS_MULTICAST )
			{
				Q_strncpy_s( adr, NET_AdrToString( chan->remote_address ), sizeof( adr ) );
				adr[strcspn( adr, ";\n" )] = 0;
				snprintf( cmd, sizeof( cmd ), "listen %s\n", adr );
				Cbuf_AddText( cmd );
				return;
			}

			Con_Printf( "Netchan_CheckForCompletion:  Lost/dropped fragment would cause stall, retrying connection\n" );
			Cbuf_AddText( "retry\n" );
		}

		p = p->next;
	}

	if ( c == intotalbuffers )
		chan->incomingready[index] = TRUE;
}

/*
=================
Netchan_Process

called when the current net_message is from remote_address
modifies net_message so that it points to the packet payload
=================
*/
qboolean Netchan_Process( netchan_t* chan )
{
	unsigned int sequence, sequence_ack;
	qboolean reliable_message, reliable_ack;
	qboolean fragmented;
	qboolean frag_message[MAX_STREAMS] = {};
	unsigned int fragid[MAX_STREAMS] = {};
	int frag_offset[MAX_STREAMS] = {};
	int frag_length[MAX_STREAMS] = {};
	int i, j;
	int wpos, rpos, len;
	float time;
	fragbuf_t* pbuf;
	flow_t* pflow;
	flowstats_t* pstats;

	if ( !cls.demoplayback && !cls.passive && !NET_CompareAdr( net_from, chan->remote_address ) )
		return FALSE;

	chan->last_received = (float)realtime;

	// get sequence numbers
	MSG_BeginReading();
	sequence = MSG_ReadLong();
	sequence_ack = MSG_ReadLong();

	if ( ( sequence_ack & NETCHAN_FRAGMENT_BIT ) && !g_modfuncs.m_pfnProcessIncomingNet )
		return FALSE;

	if ( g_modfuncs.m_pfnProcessIncomingNet && !g_modfuncs.m_pfnProcessIncomingNet( chan, &net_message ) )
		return FALSE;

	COM_UnMunge2( net_message.data + 8, net_message.cursize - 8, (byte)sequence );

	reliable_message = sequence >> 31;
	reliable_ack = sequence_ack >> 31;
	fragmented = ( sequence & NETCHAN_FRAGMENT_BIT ) != 0;

	if ( fragmented )
	{
		for ( i = 0; i < MAX_STREAMS; i++ )
		{
			if ( MSG_ReadByte() )
			{
				frag_message[i] = TRUE;
				fragid[i] = MSG_ReadLong();
				frag_offset[i] = MSG_ReadShort();
				frag_length[i] = MSG_ReadShort();
			}
		}

		if ( !Netchan_Validate( chan, frag_message, fragid, frag_offset, frag_length ) )
			return FALSE;
	}

	sequence &= ~( NETCHAN_RELIABLE_BIT | NETCHAN_FRAGMENT_BIT );
	sequence_ack &= ~( NETCHAN_RELIABLE_BIT | NETCHAN_FRAGMENT_BIT );

	if ( net_showpackets.value && net_showpackets.value != 3.0f )
	{
		time = (float)( chan == &cls.netchan ? cl.time : sv.time );
		Con_Printf( " %c <-- sz=%i seq=%i ack=%i rel=%i tm=%f\n", chan == &cls.netchan ? 'c' : 's',
			net_message.cursize, sequence, sequence_ack, reliable_message, time );
	}

//
	// discard stale or duplicated packets
//
	if ( sequence <= (unsigned int)chan->incoming_sequence )
	{
		if ( net_showdrop.value )
		{
			if ( sequence == (unsigned int)chan->incoming_sequence )
				Con_Printf( "%s:duplicate packet %i at %i\n", NET_AdrToString( chan->remote_address ), sequence,
					chan->incoming_sequence );
			else
				Con_Printf( "%s:out of order packet %i at %i\n", NET_AdrToString( chan->remote_address ), sequence,
					chan->incoming_sequence );
		}
		return FALSE;
	}

//
	// dropped packets don't keep the message from being used
//
	net_drop = sequence - ( chan->incoming_sequence + 1 );
	if ( net_drop > 0 && net_showdrop.value )
		Con_Printf( "%s:Dropped %i packets at %i\n", NET_AdrToString( chan->remote_address ), net_drop, sequence );

	// if the current outgoing reliable message has been acknowledged
	// clear the buffer to make way for the next
	if ( reliable_ack == chan->reliable_sequence && chan->incoming_acknowledged + 1 >= chan->last_reliable_sequence )
		chan->reliable_length = 0; // it has been received

//
	// if this message contains a reliable message, bump incoming_reliable_sequence
//
	chan->incoming_sequence = sequence;
	chan->incoming_acknowledged = sequence_ack;
	chan->incoming_reliable_acknowledged = reliable_ack;
	if ( reliable_message )
		chan->incoming_reliable_sequence ^= 1;

	// update statistics counters
	pflow = &chan->flow[FLOW_INCOMING];
	pstats = &pflow->stats[pflow->current & ( MAX_LATENT - 1 )];
	pstats->size = net_message.cursize + UDP_HEADER_SIZE;
	pstats->time = realtime;
	pflow->current++;
	Netchan_UpdateFlow( chan );

	if ( !fragmented )
		return TRUE;

    for (i = 0; i < MAX_STREAMS; i++) {
        if (!frag_message[i]) {
            continue;
        }

        if (fragid[i]) {
            // Every fragment of one series carries the same count. A different count starts a new
            // series, so drop the stale one instead of mixing fragments or growing the queue.
            const fragbuf_t* queued = chan->incomingbufs[i];
            if (queued && netchan_fragments::Count(static_cast<unsigned int>(queued->bufferid)) !=
                    netchan_fragments::Count(fragid[i])) {
                Netchan_ClearFragbufs(&chan->incomingbufs[i]);
                chan->incomingready[i] = FALSE;
            }

            pbuf = Netchan_FindBufferById(&chan->incomingbufs[i], fragid[i], TRUE);
            if (pbuf) {
                SZ_Clear(&pbuf->frag_message);
                SZ_Write(&pbuf->frag_message, net_message.data + msg_readcount + frag_offset[i], frag_length[i]);
                if (pbuf->frag_message.flags & FSB_OVERFLOWED) {
                    Netchan_FlushIncoming(chan, i);
                    if (chan != &cls.netchan) {
                        chan->message.flags |= FSB_OVERFLOWED;
                    }
                    return FALSE;
                }
            } else {
                Con_Printf("Netchan_Process:  Couldn't allocate or find buffer %i\n",
                    netchan_fragments::Number(fragid[i]));
            }

            Netchan_CheckForCompletion(chan, i, netchan_fragments::Count(fragid[i]));
        }

        // Remove this fragment from the packet before processing the remaining payload.
        wpos = msg_readcount + frag_offset[i];
        rpos = wpos + frag_length[i];
        len = net_message.cursize - rpos;
        for (j = 0; j < len; j++) {
            net_message.data[wpos + j] = net_message.data[rpos + j];
        }

        net_message.cursize -= frag_length[i];

        for (j = i + 1; j < MAX_STREAMS; j++) {
            frag_offset[j] -= frag_length[i];
        }
    }

	// Is there anything left to process?
	return net_message.cursize > 16;
}

/*
==============================
Netchan_AllocFragbuf

==============================
*/
fragbuf_t* Netchan_AllocFragbuf()
{
	fragbuf_t* buf;

	buf = (fragbuf_t*)Mem_ZeroMalloc( sizeof( fragbuf_t ) );
	buf->bufferid = 0;
	buf->frag_message.cursize = 0;
	buf->frag_message.data = buf->frag_message_buf;
	buf->frag_message.maxsize = FRAGMENT_SIZE;
	buf->frag_message.buffername = "Frag Buffer Alloc'd";
	buf->next = NULL;

	return buf;
}

/*
==============================
Netchan_AddFragbufToTail

==============================
*/
// tail is the link that ends the chain. Returns the new one.
fragbuf_t** Netchan_AddFragbufToTail( fragbufwaiting_t* wait, fragbuf_t** tail, fragbuf_t* buf )
{
	buf->next = NULL;
	wait->fragbufcount++;
	*tail = buf;
	return &buf->next;
}

// Adds an item to the end of a stream's waiting list
static void Netchan_AddToWaitlist( netchan_t* chan, int stream, fragbufwaiting_t* wait )
{
    fragbufwaiting_t** p = &chan->waitlist[stream];
    while ( *p )
    {
        p = &( *p )->next;
    }
    *p = wait;
}

// The file header can fill the first fragment of a small transfer. The data then starts in the next one.
static int Netchan_FirstFragmentBytes( int bytes, int headerBytes )
{
    return bytes > headerBytes ? bytes - headerBytes : 0;
}

#ifdef _MSC_VER
#pragma warning( suppress: 6262 )
#endif
void Netchan_CreateFragments_( qboolean, netchan_t* chan, sizebuf_t* msg )
{
	static const char hdr[] = "BZ2";
	constexpr unsigned int MAX_COMPRESSED_BYTES = 65536;
	char compressed[sizeof( hdr ) + MAX_COMPRESSED_BYTES];
	unsigned int compressedSize;
	const void* data;
	int chunksize;
	int remaining;
	int bytes;
	int bufferid;
	unsigned int pos;
	fragbuf_t* buf;
	fragbuf_t** tail;
	fragbufwaiting_t* wait;

	if ( !msg->cursize )
		return;

    // The message can be shared with other clients, so the compressed copy must not replace it.
	data = msg->data;
	remaining = msg->cursize;

	if ( memcmp( msg->data, hdr, sizeof( hdr ) ) )
	{
		compressedSize = msg->cursize - (int)sizeof( hdr );
        if ( compressedSize > MAX_COMPRESSED_BYTES )
        {
            compressedSize = MAX_COMPRESSED_BYTES;
        }
		if ( BZ2_bzBuffToBuffCompress( compressed + sizeof( hdr ), &compressedSize, (char*)msg->data, msg->cursize, 9,
				 0, 30 )
			 == BZ_OK )
		{
			Con_DPrintf( "Compressing split packet (%d -> %d bytes)\n", msg->cursize, (int)compressedSize );
			memcpy( compressed, hdr, sizeof( hdr ) );
			data = compressed;
			remaining = compressedSize + sizeof( hdr );
		}
	}

	chunksize = chan->pfnNetchan_Blocksize( chan->connection_status );

	wait = (fragbufwaiting_t*)Mem_ZeroMalloc( sizeof( fragbufwaiting_t ) );

	pos = 0;
	bufferid = 1;
	tail = &wait->fragbufs;
	while ( remaining > 0 )
	{
		bytes = remaining < chunksize ? remaining : chunksize;
		remaining -= bytes;

		buf = Netchan_AllocFragbuf();
		buf->bufferid = bufferid++;

		// Copy in data
		SZ_Clear( &buf->frag_message );
		SZ_Write( &buf->frag_message, static_cast<const byte*>( data ) + pos, bytes );
		pos += bytes;

		tail = Netchan_AddFragbufToTail( wait, tail, buf );
	}

	Netchan_AddToWaitlist( chan, FRAG_NORMAL_STREAM, wait );
}

/*
==============================
Netchan_CreateFragments

==============================
*/
void Netchan_CreateFragments( qboolean server, netchan_t* chan, sizebuf_t* msg )
{
	// Always queue any pending reliable data ahead of the fragmentation buffer
	if ( chan->message.cursize > 0 )
	{
		Netchan_CreateFragments_( server, chan, &chan->message );
		chan->message.cursize = 0;
	}

	Netchan_CreateFragments_( server, chan, msg );
}

/*
==============================
Netchan_FragSend

Fragmentation buffer is full and user is prepared to send
==============================
*/
void Netchan_FragSend( netchan_t* chan )
{
	fragbufwaiting_t* wait;
	int i;

	if ( !chan )
		return;

	for ( i = 0; i < MAX_STREAMS; i++ )
	{
		// Already something queued up, just leave in waitlist
		if ( chan->fragbufs[i] )
			continue;

		// Nothing to queue?
		wait = chan->waitlist[i];
		if ( !wait )
			continue;

        if ( wait->fragbufcount == WAITING_FILE_FRAGMENT_COUNT )
        {
            const waitingfile_t* file = reinterpret_cast<const waitingfile_t*>( wait );
            const char* filename = reinterpret_cast<const char*>( file + 1 );
            wait->fragbufcount = 0;
            if ( !Netchan_BuildFileFragments( chan, filename, file->chunksize, wait )
                 && !Netchan_ReportFailedTransfer( chan, filename ) )
            {
                // No room for the reply yet: try again when the reliable buffer has been sent.
                wait->fragbufcount = WAITING_FILE_FRAGMENT_COUNT;
                continue;
            }
        }

		chan->waitlist[i] = wait->next;
		wait->next = NULL;

		// Copy in to fragbuf
		chan->fragbufs[i] = wait->fragbufs;
		chan->fragbufcount[i] = wait->fragbufcount;

		// Throw away wait list
		Mem_Free( wait );
	}
}

/*
==============================
Netchan_FlushIncoming

==============================
*/
void Netchan_FlushIncoming(netchan_t* chan, int stream) {
    SZ_Clear(&net_message);
    msg_readcount = 0;
    Netchan_ClearFragbufs(&chan->incomingbufs[stream]);
    chan->incomingready[stream] = FALSE;
}

// Sets filename as soon as it is known, also when the file cannot be stored.
static qboolean Netchan_StoreFileFragments(netchan_t* chan, char (&filename)[MAX_PATH]) {
    if (!chan->incomingready[FRAG_FILE_STREAM]) {
        return FALSE;
    }

    const fragbuf_t* first = chan->incomingbufs[FRAG_FILE_STREAM];
    if (!first) {
        Con_Printf("Netchan_CopyFileFragments: Called with no fragments readied\n");
        chan->incomingready[FRAG_FILE_STREAM] = FALSE;
        return FALSE;
    }

    const int firstSize = first->frag_message.cursize;
    if (firstSize < 0 || firstSize > first->frag_message.maxsize || firstSize > net_message.maxsize) {
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return FALSE;
    }

    SZ_Clear(&net_message);
    MSG_BeginReading();
    SZ_Write(&net_message, first->frag_message.data, firstSize);

    Q_strncpy_s(filename, MSG_ReadString(), sizeof(filename));

    char compressor[netchan_fragments::CompressorNameBytes];
    Q_strncpy_s(compressor, MSG_ReadString(), sizeof(compressor));
    const bool compressed = _stricmp(compressor, "bz2") == 0;
    const int declaredSize = MSG_ReadLong();
    if (msg_badread || (compressed && declaredSize <= 0)) {
        Con_Printf("Invalid file fragment header\n");
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return FALSE;
    }

    const bool customResource = filename[0] == '!';
    const bool serverActive = Host_IsServerActive();
    if (!g_bIsDedicatedServer && !serverActive && !cl_allow_download.value) {
        Con_Printf("File fragment received but cl_allow_download set to 0, ignoring\n");
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return FALSE;
    }

    if (!filename[0]) {
        Con_Printf("File fragment received with no filename\n");
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return FALSE;
    }

    if (Q_strstr(filename, "..")) {
        Con_Printf("File fragment received with relative path, ignoring\n");
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return FALSE;
    }

    if (!customResource &&
        (!IsSafeFileToDownload(filename) || download_names::IsStartupSequenceFile(filename) || serverActive)) {
        Con_Printf("File fragment received with bad path, ignoring\n");
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return FALSE;
    }

    if (!customResource && FS_FileExists(filename)) {
        Con_Printf("Can't download %s, already exists\n", filename);
        Q_strncpy_s(chan->incomingfilename, filename, sizeof(chan->incomingfilename));
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return TRUE;
    }

    // The file header lives in the first fragment. The filesystem uses signed byte counts.
    const int headerSize = msg_readcount;
    int fileSize = firstSize - headerSize;
    for (const fragbuf_t* part = first->next; part; part = part->next) {
        const int partSize = part->frag_message.cursize;
        if (partSize < 0 || partSize > part->frag_message.maxsize || partSize > INT_MAX - fileSize) {
            Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
            return FALSE;
        }
        fileSize += partSize;
    }

    // The declared size is read from the wire, so bound it before allocating the decompression target.
    const int maxFileSize = netchan_fragments::MaxFileBytes(customResource);
    if ((compressed && declaredSize > maxFileSize) || (!compressed && fileSize > maxFileSize)) {
        Con_Printf("File fragment for %s exceeds %d bytes, ignoring\n", filename, maxFileSize);
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return FALSE;
    }

    char* buffer = static_cast<char*>(Mem_Malloc(static_cast<size_t>(fileSize) + 1));
    if (!buffer) {
        Con_Printf("Buffer allocation failed for file %s\n", filename);
        Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);
        return FALSE;
    }

    int offset = 0;
    int skip = headerSize;
    for (const fragbuf_t* part = first; part; part = part->next) {
        const int partSize = part->frag_message.cursize - skip;
        Q_memcpy(buffer + offset, part->frag_message.data + skip, partSize);
        offset += partSize;
        skip = 0;
    }
    buffer[fileSize] = '\0';
    Netchan_FlushIncoming(chan, FRAG_FILE_STREAM);

    if (compressed) {
        const auto expectedSize = static_cast<unsigned int>(declaredSize);
        char* uncompressed = static_cast<char*>(Mem_Malloc(expectedSize));
        unsigned int actualSize = expectedSize;
        Con_DPrintf("Decompressing file %s (%d -> %d bytes)\n", filename, fileSize, declaredSize);
        if (!uncompressed ||
            BZ2_bzBuffToBuffDecompress(uncompressed, &actualSize, buffer, fileSize, 1, 0) != BZ_OK ||
            actualSize != expectedSize) {
            Con_Printf("Decompression failed for %s\n", filename);
            Mem_Free(uncompressed);
            Mem_Free(buffer);
            return FALSE;
        }
        Mem_Free(buffer);
        buffer = uncompressed;
        fileSize = declaredSize;
    }

    if (customResource) {
        Mem_Free(chan->tempbuffer);
        chan->tempbuffer = buffer;
        chan->tempbuffersize = fileSize;
    } else {
        char filedir[MAX_PATH];
        Q_strncpy_s(filedir, filename, sizeof(filedir));
        COM_FixSlashes(filedir);
#if defined(_WIN32)
        char* basename = std::strrchr(filedir, '\\');
#else
        char* basename = std::strrchr(filedir, '/');
#endif
        if (basename) {
            *basename = '\0';
            FS_CreateDirHierarchy(filedir, "GAMEDOWNLOAD");
        }

        FileHandle_t handle = FS_OpenPathID(filename, "wb", "GAMEDOWNLOAD");
        if (!handle) {
            Con_Printf("File open failed %s\n", filename);
            Mem_Free(buffer);
            return FALSE;
        }

        Sys_Printf(const_cast<char*>("COM_WriteFile: %s\n"), filename);
        FS_Write(buffer, fileSize, 1, handle);
        FS_Close(handle);
        Mem_Free(buffer);
    }

    Q_strncpy_s(chan->incomingfilename, filename, sizeof(chan->incomingfilename));
    return TRUE;
}

qboolean Netchan_CopyFileFragments(netchan_t* chan) {
    char filename[MAX_PATH] = "";
    if (Netchan_StoreFileFragments(chan, filename)) {
        return TRUE;
    }
    // The server does not send the file again. If the client has an HTTP copy, CL_ProcessFile uses that instead.
    if (chan != &cls.netchan || !filename[0] || !CL_HasReservedHTTPDownload(filename)) {
        return FALSE;
    }
    Q_strncpy_s(chan->incomingfilename, filename, sizeof(chan->incomingfilename));
    return TRUE;
}

#ifdef _MSC_VER
#pragma warning( suppress: 6262 )
#endif
qboolean Netchan_CopyNormalFragments(netchan_t* chan) {
    if (!chan->incomingready[FRAG_NORMAL_STREAM]) {
        return FALSE;
    }

    const fragbuf_t* first = chan->incomingbufs[FRAG_NORMAL_STREAM];
    if (!first) {
        Con_Printf("Netchan_CopyNormalFragments: Called with no fragments readied\n");
        chan->incomingready[FRAG_NORMAL_STREAM] = FALSE;
        return FALSE;
    }

    SZ_Clear(&net_message);
    MSG_BeginReading();
    for (const fragbuf_t* part = first; part; part = part->next) {
        const int partSize = part->frag_message.cursize;
        if (partSize < 0 || partSize > part->frag_message.maxsize || !SZ_HasSpace(&net_message, partSize)) {
            Netchan_FlushIncoming(chan, FRAG_NORMAL_STREAM);
            return FALSE;
        }
        SZ_Write(&net_message, part->frag_message.data, partSize);
    }
    Netchan_ClearFragbufs(&chan->incomingbufs[FRAG_NORMAL_STREAM]);
    chan->incomingready[FRAG_NORMAL_STREAM] = FALSE;

    constexpr char CompressionHeader[] = "BZ2";
    constexpr int HeaderSize = sizeof(CompressionHeader);
    if (net_message.cursize >= HeaderSize &&
        std::memcmp(net_message.data, CompressionHeader, HeaderSize) == 0) {
        constexpr int MaxReassembledMessageBytes = static_cast<int>(netchan_fragments::MaxReassembledMessageBytes);
        char uncompressed[MaxReassembledMessageBytes];
        unsigned int uncompressedSize = net_message.maxsize < MaxReassembledMessageBytes
            ? net_message.maxsize : MaxReassembledMessageBytes;
        char* compressed = reinterpret_cast<char*>(net_message.data + HeaderSize);
        const int compressedSize = net_message.cursize - HeaderSize;
        if (compressedSize == 0 ||
            BZ2_bzBuffToBuffDecompress(uncompressed, &uncompressedSize, compressed, compressedSize, 1, 0) != BZ_OK) {
            SZ_Clear(&net_message);
            return FALSE;
        }

        std::memcpy(net_message.data, uncompressed, uncompressedSize);
        net_message.cursize = static_cast<int>(uncompressedSize);
    }

    return net_message.cursize > 0;
}

// Opens a file that a transfer may send, or returns null. Reading a byte refuses directories, which open like files.
static FileHandle_t Netchan_OpenTransferFile(netchan_t* chan, const char* filename) {
    FileHandle_t handle = FS_Open(filename, "rb");
    if (!handle) {
        Con_Printf("Warning:  Unable to open %s for transfer\n", filename);
        return nullptr;
    }

    const unsigned int filesize = FS_Size(handle);
    if (filesize > static_cast<unsigned int>(INT_MAX)
        || static_cast<float>(filesize) > sv_filetransfermaxsize.value) {
        FS_Close(handle);
        Con_Printf("Warning:  File %s is too big to transfer from host %s\n", filename,
            NET_AdrToString(chan->remote_address));
        return nullptr;
    }

    char firstByte;
    if (filesize > 0 && FS_Read(&firstByte, sizeof(firstByte), 1, handle) != static_cast<int>(sizeof(firstByte))) {
        FS_Close(handle);
        Con_Printf("Warning:  Unable to read %s for transfer\n", filename);
        return nullptr;
    }
    FS_Seek(handle, 0, FILESYSTEM_SEEK_HEAD);
    return handle;
}

// Compresses an open file into compressedFilename. Returns the compressed size, or 0 when the file does not shrink
// or the copy cannot be stored. A file that cannot be read completely clears readable.
static int Netchan_CompressTransferFile(FileHandle_t handle, int filesize, const char* filename,
    const char* compressedFilename, bool& readable) {
    char* uncompressed = static_cast<char*>(Mem_Malloc(filesize));
    char* compressed = static_cast<char*>(Mem_Malloc(filesize));
    unsigned int compressedSize = filesize;
    int storedSize = 0;

    readable = uncompressed && compressed && FS_Read(uncompressed, filesize, 1, handle) == filesize;
    if (readable
        && BZ2_bzBuffToBuffCompress(compressed, &compressedSize, uncompressed, filesize, 9, 0, 30) == BZ_OK) {
        FileHandle_t output = FS_Open(compressedFilename, "wb");
        if (output) {
            Con_DPrintf("Creating compressed version of file %s (%d -> %d)\n", filename, filesize,
                static_cast<int>(compressedSize));
            const int written = FS_Write(compressed, compressedSize, 1, output);
            FS_Close(output);
            if (written == static_cast<int>(compressedSize)) {
                storedSize = written;
            } else {
                // A partial copy would be used for every later transfer.
                FS_RemoveFile(compressedFilename, nullptr);
            }
        }
    }

    Mem_Free(uncompressed);
    Mem_Free(compressed);
    return storedSize;
}

// Creates the fragments of a waiting file. Returns false if the file can no longer be sent.
static bool Netchan_BuildFileFragments(netchan_t* chan, const char* filename, int chunksize, fragbufwaiting_t* wait) {
    char compressedFilename[MAX_PATH];
    snprintf(compressedFilename, sizeof(compressedFilename), "%s.ztmp", filename);

    FileHandle_t handle = Netchan_OpenTransferFile(chan, filename);
    if (!handle) {
        return false;
    }

    const int filesize = static_cast<int>(FS_Size(handle));
    int compressedSize = 0;
    if (FS_GetFileTime(compressedFilename) >= FS_GetFileTime(filename)) {
        FileHandle_t compressedFile = FS_Open(compressedFilename, "rb");
        if (compressedFile) {
            compressedSize = static_cast<int>(FS_Size(compressedFile));
            FS_Close(compressedFile);
        }
    }

    bool readable = true;
    if (compressedSize <= 0 && filesize > 0 && sv_filetransfercompression.value) {
        compressedSize = Netchan_CompressTransferFile(handle, filesize, filename, compressedFilename, readable);
    }
    FS_Close(handle);
    if (!readable) {
        Con_Printf("Warning:  Unable to read %s for transfer\n", filename);
        return false;
    }

    const bool compressed = compressedSize > 0;
    int remaining = compressed ? compressedSize : filesize;
    int pos = 0;
    int bufferid = 1;
    fragbuf_t** tail = &wait->fragbufs;
    while (remaining > 0) {
        int send = remaining < chunksize ? remaining : chunksize;

        fragbuf_t* buf = Netchan_AllocFragbuf();
        buf->bufferid = bufferid++;
        SZ_Clear(&buf->frag_message);

        if (!wait->fragbufs) {
            MSG_WriteString(&buf->frag_message, filename);
            MSG_WriteString(&buf->frag_message, compressed ? "bz2" : "uncompressed");
            MSG_WriteLong(&buf->frag_message, filesize);
            send = Netchan_FirstFragmentBytes(send, buf->frag_message.cursize);
        }

        buf->iscompressed = compressed;
        buf->foffset = pos;
        buf->isfile = TRUE;
        buf->size = send;
        Q_strncpy_s(buf->filename, filename, sizeof(buf->filename));

        pos += send;
        remaining -= send;
        tail = Netchan_AddFragbufToTail(wait, tail, buf);
    }
    return true;
}

// Queues a file for transfer. Returns 0 if it cannot be sent. Clients request every missing file at once, so a request
// waits as a small record, and the fragments are built when the files before it are done.
int Netchan_CreateFileFragments(qboolean, netchan_t* chan, char* filename) {
    int waitingFiles = 0;
    for (const fragbufwaiting_t* wait = chan->waitlist[FRAG_FILE_STREAM]; wait; wait = wait->next) {
        if (wait->fragbufcount == WAITING_FILE_FRAGMENT_COUNT) {
            ++waitingFiles;
        }
    }
    if (waitingFiles >= netchan_fragments::MaxWaitingFiles) {
        Con_DPrintf("Too many files are waiting for transfer to %s\n", NET_AdrToString(chan->remote_address));
        return 0;
    }

    FileHandle_t handle = Netchan_OpenTransferFile(chan, filename);
    if (!handle) {
        return 0;
    }
    FS_Close(handle);

    const size_t nameBytes = std::strlen(filename) + 1;
    auto* file = static_cast<waitingfile_t*>(Mem_ZeroMalloc(static_cast<int>(sizeof(waitingfile_t) + nameBytes)));
    file->wait.fragbufcount = WAITING_FILE_FRAGMENT_COUNT;
    file->chunksize = chan->pfnNetchan_Blocksize(chan->connection_status);
    std::memcpy(file + 1, filename, nameBytes);
    Netchan_AddToWaitlist(chan, FRAG_FILE_STREAM, &file->wait);
    return 1;
}

/*
==============================
Netchan_CreateFileFragmentsFromBuffer

==============================
*/
// Returns 0 if the buffer was not queued.
int Netchan_CreateFileFragmentsFromBuffer(
	qboolean, netchan_t* chan, char* filename, byte* uncompressed_pbuf, int uncompressed_size )
{
	int chunksize;
	int send;
	int remaining;
	int pos;
	int bufferid;
	qboolean firstfragment;
	qboolean bCompressed;
	unsigned int size;
	char* pbuf;
	fragbuf_t* buf;
	fragbuf_t** tail;
	fragbufwaiting_t* wait;

    if ( uncompressed_size <= 0 )
    {
        return 0;
    }

    int waitingBuffers = 0;
    for ( const fragbufwaiting_t* queued = chan->waitlist[FRAG_FILE_STREAM]; queued; queued = queued->next )
    {
        if ( queued->fragbufs && queued->fragbufs->isbuffer )
        {
            ++waitingBuffers;
        }
    }
    if ( waitingBuffers >= netchan_fragments::MaxWaitingBuffers )
    {
        Con_DPrintf( "Too many buffers are waiting for transfer to %s\n", NET_AdrToString( chan->remote_address ) );
        return 0;
    }

	size = uncompressed_size;
	pbuf = (char*)Mem_Malloc( uncompressed_size );

	bCompressed = TRUE;
	if ( BZ2_bzBuffToBuffCompress( pbuf, &size, (char*)uncompressed_pbuf, uncompressed_size, 9, 0, 30 ) != BZ_OK )
	{
		bCompressed = FALSE;
		Mem_Free( pbuf );
		pbuf = (char*)uncompressed_pbuf;
		size = uncompressed_size;
	}
	else
		Con_DPrintf( "Compressed %s for transmission (%d -> %d)\n", filename, uncompressed_size, (int)size );

	chunksize = chan->pfnNetchan_Blocksize( chan->connection_status );

	wait = (fragbufwaiting_t*)Mem_ZeroMalloc( sizeof( fragbufwaiting_t ) );

	remaining = size;
	pos = 0;
	bufferid = 1;
	tail = &wait->fragbufs;
	firstfragment = TRUE;
	while ( remaining > 0 )
	{
		send = remaining < chunksize ? remaining : chunksize;

		buf = Netchan_AllocFragbuf();
		buf->bufferid = bufferid++;

		SZ_Clear( &buf->frag_message );

		// 
		if ( firstfragment )
		{
			firstfragment = FALSE;

			MSG_WriteString( &buf->frag_message, filename );
			MSG_WriteString( &buf->frag_message, bCompressed ? "bz2" : "uncompressed" );
			MSG_WriteLong( &buf->frag_message, uncompressed_size );

			send = Netchan_FirstFragmentBytes( send, buf->frag_message.cursize );
		}

		buf->foffset = pos;
		buf->isbuffer = TRUE;
		buf->isfile = TRUE;
		buf->size = send;

		MSG_WriteBuf( &buf->frag_message, send, pbuf + pos );

		pos += send;
		remaining -= send;

		tail = Netchan_AddFragbufToTail( wait, tail, buf );
	}

    if ( bCompressed )
    {
        Mem_Free( pbuf );
    }

	Netchan_AddToWaitlist( chan, FRAG_FILE_STREAM, wait );
	return 1;
}

/*
===============
Netchan_OutOfBand

Sends an out-of-band datagram
================
*/
void Netchan_OutOfBand( netsrc_t sock, netadr_t adr, int length, byte* data )
{
	sizebuf_t send;
	byte send_buf[NET_MAX_MESSAGE];

	// write the packet header
	send.buffername = "Netchan_OutOfBand";
	send.maxsize = sizeof( send_buf );
	send.cursize = 0;
	send.data = send_buf;
	send.flags = FSB_ALLOWOVERFLOW;

	MSG_WriteLong( &send, -1 ); // -1 sequence means out of band
	SZ_Write( &send, data, length );

	// send the datagram
	if ( !cls.demoplayback )
		NET_SendPacket( sock, send.cursize, send.data, adr );
}

/*
===============
Netchan_OutOfBandPrint

Sends a text message in an out-of-band datagram
================
*/
void Netchan_OutOfBandPrint( netsrc_t sock, netadr_t adr, char* format, ... )
{
	va_list argptr;
	static char string[8192]; // ??? why static?

	va_start( argptr, format );
	vsnprintf( string, sizeof( string ), format, argptr );
	va_end( argptr );

	Netchan_OutOfBand( sock, adr, Q_strlen( string ) + 1, (byte*)string );
}

/*
==============
Netchan_Setup

called to open a channel to a remote system
==============
*/
void Netchan_Setup( netsrc_t socketnumber, netchan_t* chan, netadr_t adr, int player_slot, void* connection_status,
	int ( *pfnNetchan_Blocksize )( void* ) )
{
	Netchan_Clear( chan );

	Q_memset( chan, 0, sizeof( *chan ) );

	chan->player_slot = player_slot + 1;
	chan->sock = socketnumber;
	chan->remote_address = adr;
	chan->last_received = (float)realtime;
	chan->connect_time = (float)realtime;

	chan->message.data = chan->message_buf;
	chan->message.flags = FSB_ALLOWOVERFLOW;
	chan->outgoing_sequence = 1;
	chan->connection_status = connection_status;
	chan->message.maxsize = sizeof( chan->message_buf );
	chan->message.buffername = "netchan->message";
	chan->rate = 30000.0;
	chan->pfnNetchan_Blocksize = pfnNetchan_Blocksize;
}

/*
==============================
Netchan_UpdateProgress

==============================
*/
void Netchan_UpdateProgress( netchan_t* chan )
{
	fragbuf_t* p;
	int i, c;
	int len;
	unsigned int total;
	float percent, bestpercent;
	char sz[1024];

	scr_downloading.value = -1.0f;
	gDownloadFile[0] = 0;

	if ( net_drawslider.value != 1.0f && !chan->incomingbufs[FRAG_FILE_STREAM] )
		return;

	bestpercent = 0.0f;
	c = 0;
	for ( i = MAX_STREAMS - 1; i >= 0; i-- )
	{
		// Receiving data
		if ( chan->incomingbufs[i] )
		{
			for ( p = chan->incomingbufs[i]; p; p = p->next )
				c++;

			p = chan->incomingbufs[i];
			total = (unsigned short)p->bufferid;
			if ( total )
			{
				percent = (float)( (float)c * 100.0 / (float)total );
				if ( percent > bestpercent )
					bestpercent = percent;
			}

			if ( i == FRAG_FILE_STREAM )
			{
				len = 0;
				while ( len < 129 && p->frag_message.data[len] )
				{
					sz[len] = p->frag_message.data[len];
					len++;
				}
				sz[len] = 0;

				if ( Q_strlen( sz ) > 0 && ( sz[0] != '!' || !Q_strncmp( sz, "!ModuleC.dll", 11 ) ) )
				{
					Q_strncpy( gDownloadFile, sz, sizeof( gDownloadFile ) - 1 );
					gDownloadFile[sizeof( gDownloadFile ) - 1] = 0;
				}
			}
		}
		// Sending data
		else if ( chan->fragbufs[i] && chan->fragbufcount[i] )
		{
			percent = (float)( (float)chan->fragbufs[i]->bufferid * 100.0 / (float)chan->fragbufcount[i] );
			if ( percent > bestpercent )
				bestpercent = percent;
		}
	}

	scr_downloading.value = bestpercent;
}

/*
===============
Netchan_Init

===============
*/
void Netchan_Init()
{
	Cvar_RegisterVariable( &net_log );
	Cvar_RegisterVariable( &net_showpackets );
	Cvar_RegisterVariable( &net_showdrop );
	Cvar_RegisterVariable( &net_chokeloopback );
	Cvar_RegisterVariable( &net_drawslider );
	Cvar_RegisterVariable( &sv_filetransfercompression );
	Cvar_RegisterVariable( &sv_filetransfermaxsize );
}

/*
==============================
Netchan_FindBufferById

==============================
*/
fragbuf_t* Netchan_FindBufferById( fragbuf_t** pplist, int id, qboolean allocate )
{
	fragbuf_t* pbuf;

	for ( pbuf = *pplist; pbuf; pbuf = pbuf->next )
	{
		if ( pbuf->bufferid == id )
			return pbuf;
	}

	if ( !allocate )
		return NULL;

	// Create new entry
	pbuf = (fragbuf_t*)Mem_ZeroMalloc( sizeof( fragbuf_t ) );
	pbuf->bufferid = id;
	pbuf->frag_message.cursize = 0;
	pbuf->frag_message.data = pbuf->frag_message_buf;
	pbuf->frag_message.maxsize = FRAGMENT_SIZE;
	pbuf->frag_message.buffername = "Frag Buffer";
	pbuf->frag_message.flags = FSB_ALLOWOVERFLOW;
	pbuf->next = NULL;

	Netchan_AddBufferToList( pplist, pbuf );

	return pbuf;
}

qboolean Netchan_Validate(netchan_t* chan, qboolean* frag_message, unsigned int* fragid, int* frag_offset,
    int* frag_length) {
    if (msg_badread) {
        return FALSE;
    }

    int present[MAX_STREAMS];
    std::uint32_t ids[MAX_STREAMS];
    int offsets[MAX_STREAMS];
    int lengths[MAX_STREAMS];
    for (int stream = 0; stream < MAX_STREAMS; ++stream) {
        present[stream] = frag_message[stream];
        ids[stream] = fragid[stream];
        offsets[stream] = frag_offset[stream];
        lengths[stream] = frag_length[stream];
    }

    const bool serverReceiving = chan != &cls.netchan;
    return netchan_fragments::ValidateHeaders(present, ids, offsets, lengths, msg_readcount, net_message.cursize,
        serverReceiving) ? TRUE : FALSE;
}

/*
==============================
Netchan_AddBufferToList

==============================
*/
void Netchan_AddBufferToList(fragbuf_t** list, fragbuf_t* fragment) {
    fragment->next = nullptr;
    if (!list) {
        return;
    }

    const auto number = netchan_fragments::Number(static_cast<unsigned int>(fragment->bufferid));
    while (*list && netchan_fragments::Number(static_cast<unsigned int>((*list)->bufferid)) <= number) {
        list = &(*list)->next;
    }
    fragment->next = *list;
    *list = fragment;
}

/*
==============================
Netchan_IsSending

==============================
*/
qboolean Netchan_IsSending( netchan_t* chan )
{
	return chan->fragbufs[FRAG_NORMAL_STREAM] || chan->fragbufs[FRAG_FILE_STREAM];
}

/*
==============================
Netchan_IsReceiving

==============================
*/
qboolean Netchan_IsReceiving( netchan_t* chan )
{
	return chan->incomingbufs[FRAG_NORMAL_STREAM] || chan->incomingbufs[FRAG_FILE_STREAM];
}

int Netchan_CompressPacket()
{
	return 0;
}

qboolean Netchan_DecompressPacket( sizebuf_t* )
{
	return FALSE;
}

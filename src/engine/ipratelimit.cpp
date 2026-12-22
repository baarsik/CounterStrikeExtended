#include "ipratelimit.h"
#include "cvar.h"

#include <cstring>
#include <ctime>

extern cvar_t max_queries_sec;
extern cvar_t max_queries_sec_global;
extern cvar_t max_queries_window;

CIPRateLimit::CIPRateLimit() : m_IPTree( 0, TREE_START_SIZE, LessIP )
{
	m_iGlobalCount = 0;
	m_lLastTime = -1;
	m_lLastSweep = -1;
}

CIPRateLimit::~CIPRateLimit()
{
}

bool CIPRateLimit::LessIP( const iprate_s& lhs, const iprate_s& rhs )
{
	return lhs.ip < rhs.ip;
}

bool CIPRateLimit::CheckIP( netadr_t adr )
{
	long curTime = (long)time( NULL );
	unsigned int ip;
	float window;
	int i;

	memcpy( &ip, adr.ip, sizeof( ip ) );

    // One pass per second is enough to expire entries and keeps the cost per packet small.
    if ( m_IPTree.Count() > TREE_MAX_SIZE && curTime != m_lLastSweep )
    {
        m_lLastSweep = curTime;
        i = m_IPTree.LastInorder();
        while ( i != m_IPTree.InvalidIndex() )
        {
            const int previous = m_IPTree.PrevInorder( i );
            const iprate_s& entry = m_IPTree.Element( i );
            if ( curTime - entry.lastTime > TREE_EXPIRE_SECONDS && entry.ip != ip )
            {
                m_IPTree.RemoveAt( i );
            }
            i = previous;
        }
    }

	iprate_s find = {};
	find.ip = ip;
	i = m_IPTree.Find( find );
	window = max_queries_window.value;

	if ( !m_IPTree.IsValidIndex( i ) )
	{
        // A source that finds the tree full is still counted by the global limit below.
        if ( m_IPTree.Count() < TREE_HARD_LIMIT )
        {
            iprate_s entry;
            entry.ip = ip;
            entry.lastTime = curTime;
            entry.count = 1;
            m_IPTree.Insert( entry );
        }
	}
	else
	{
		iprate_s& entry = m_IPTree.Element( i );

		entry.count++;
		if ( curTime - entry.lastTime <= window )
		{
			if ( entry.count / window > max_queries_sec.value )
				return false;
		}
		else
		{
			entry.lastTime = curTime;
			entry.count = 1;
		}
	}

	m_iGlobalCount++;
	if ( curTime - m_lLastTime <= window )
		return m_iGlobalCount / window <= max_queries_sec_global.value;

	m_iGlobalCount = 1;
	m_lLastTime = curTime;
	return true;
}

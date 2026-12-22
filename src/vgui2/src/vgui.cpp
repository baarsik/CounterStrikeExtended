//========= Copyright © 1996-2003, Valve LLC, All rights reserved. ============
//
// The copyright to the contents herein is the property of Valve, L.L.C.
// The contents may be used and/or copied only with the written permission of
// Valve, L.L.C., or in accordance with the terms and conditions stipulated in
// the agreement/contract under which the contents have been supplied.
//
// Purpose: Core implementation of vgui
//
// $NoKeywords: $
//=============================================================================

#include "vgui_internal.h"
#if defined(__APPLE__)
#include "../../public/native_vgui_completion.h"
#include <pthread.h>
#endif

#include "VPanel.h"
#include "KeyValues.h"
#include "vgui_messages.h"
#include "interface.h"
#include "utllinkedlist.h"
#include "utlvector.h"
#include "utlpriorityqueue.h"
#include "vgui/ISurface.h"
#include "vgui/IVGui.h"
#include "vgui/IPanel.h"
#include "vgui/IInputInternal.h"
#include "vgui/ISystem.h"
#include "vgui/IClientPanel.h"

#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "buildslave_assert.h"
#define ASSERT_FILE BUILDSLAVE_PATH( L"vgui2\\src\\vgui.cpp" )

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef PostMessage
#undef SendMessage
#undef GetClassName
#undef GetCurrentTime
#endif

#ifndef null
#define null 0L
#endif

#define PANEL_LIST_SIZE		1024
#define MAX_DEBUG_MESSAGE	2048

#define DEFAULT_VGUI_CONTEXT	((vgui2::HContext)~0)
#define INVALID_VGUI_PANEL	((vgui2::HPanel)~0)

namespace {
constexpr double MillisecondsPerSecond = 1000.0;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
bool PriorityQueueComp( const MessageItem_t& x, const MessageItem_t& y )
{
	if ( x._arrivalTime > y._arrivalTime )
	{
		return true;
	}
	else if ( x._arrivalTime < y._arrivalTime )
	{
		return false;
	}

	return ( x._messageID > y._messageID );
}

namespace vgui2
{

//-----------------------------------------------------------------------------
// Purpose: Used to reference panels in a safe manner
//-----------------------------------------------------------------------------
struct SerialPanel_t
{
	unsigned short	m_iSerialNumber;
	vgui2::VPANEL	m_pPanel;
};

}

class CVGui : public vgui2::IVGui
{
public:
	CVGui();
	~CVGui() override;

	bool Init( CreateInterfaceFn* factoryList, int numFactories ) override;
	void Shutdown() override;
#if defined(__APPLE__)
    cse::vgui_completion::Result FinishNativeClient(const void* selectedSurface) noexcept;
#endif

	void Start() override;
	void Stop() override;
	bool IsRunning() override;
	void RunFrame() override;

	void ShutdownMessage( unsigned int shutdownID ) override;

	vgui2::VPANEL AllocPanel() override;
	void FreePanel( vgui2::VPANEL panel ) override;

	void DPrintf( const char* format, ... ) override;
	void DPrintf2( const char* format, ... ) override;
	void SpewAllActivePanelNames() override;

	vgui2::HPanel PanelToHandle( vgui2::VPANEL panel ) override;
	vgui2::VPANEL HandleToPanel( vgui2::HPanel index ) override;
	void MarkPanelForDeletion( vgui2::VPANEL panel ) override;

	void AddTickSignal( vgui2::VPANEL panel, int intervalMilliseconds ) override;
	void RemoveTickSignal( vgui2::VPANEL panel ) override;

	void PostMessage( vgui2::VPANEL target, KeyValues* params, vgui2::VPANEL from, float delaySeconds ) override;

	vgui2::HContext CreateContext() override;
	void DestroyContext( vgui2::HContext context ) override;
	void AssociatePanelWithContext( vgui2::HContext context, vgui2::VPANEL pRoot ) override;
	void ActivateContext( vgui2::HContext context ) override;

	void SetSleep( bool state ) override;
	bool GetShouldVGuiControlSleep() override;

	struct Tick_t
	{
		vgui2::VPANEL	panel;
		int				interval;
        double nextTickTime;

		// Debugging
		char			panelname[64];
	};

private:
#if defined(__APPLE__)
    friend void vgui2::DispatchStandaloneInputMessages();
    bool m_nativeSealed = false;
    bool m_nativeOwnerSet = false;
    pthread_t m_nativeOwner{};
    unsigned int m_nativeFrameDepth = 0;
#endif
	struct Context_t
	{
		vgui2::HInputContext	m_hInputContext;
	};

	void PanelCreated( vgui2::VPanel* panel );
	void PanelDeleted( vgui2::VPanel* panel );
	bool DispatchMessages();
	void ClearMessageQueues();
	void DestroyAllContexts();

	bool													m_bRunning;
	// safe panel handle stuff
	CUtlLinkedList< vgui2::SerialPanel_t, unsigned short >	m_PanelList;
	unsigned short											m_iNextSerialNumber;
	bool													m_bInitialized;
	int														m_iCurrentMessageID;
	bool													m_bDoSleep;

	CUtlVector< Tick_t* >									m_TickSignalVec;
	CUtlLinkedList< Context_t, unsigned short >				m_Contexts;
	bool													m_InDispatcher;
	vgui2::HContext											m_hContext;
	Context_t												m_DefaultContext;

	// message queue. holds all vgui messages generated by windows events
	CUtlLinkedList< MessageItem_t, short >					m_MessageQueue;
	// secondary message queue, holds all vgui messages generated by vgui
	CUtlLinkedList< MessageItem_t, short >					m_SecondaryQueue;
	// timing queue, holds all the messages that have to arrive at a specified time
	CUtlPriorityQueue< MessageItem_t >						m_DelayedMessageQueue;
};

using vgui2::IVGui;

CVGui g_VGui;
namespace vgui2
{
IVGui* g_pIVgui = &g_VGui;
#if defined(__APPLE__)
void DispatchStandaloneInputMessages() {
    if (!g_VGui.m_InDispatcher) {
        g_VGui.DispatchMessages();
    }
}
#endif
}
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CVGui, IVGui, "VGUI_ivgui006", g_VGui );

CVGui::CVGui() :
	m_PanelList( PANEL_LIST_SIZE, PANEL_LIST_SIZE ),
	m_DelayedMessageQueue( 0, 4, PriorityQueueComp )
{
	m_bRunning = false;
	m_bInitialized = false;
	m_iCurrentMessageID = 0;
	m_bDoSleep = true;
	m_InDispatcher = false;
	m_hContext = DEFAULT_VGUI_CONTEXT;
	m_iNextSerialNumber = 0;
	m_DefaultContext.m_hInputContext = DEFAULT_INPUT_CONTEXT;
}

CVGui::~CVGui()
{
}

void CVGui::SpewAllActivePanelNames()
{
	for ( int i = m_PanelList.Head(); i != m_PanelList.InvalidIndex(); i = m_PanelList.Next( (unsigned short)i ) )
	{
		vgui2::VPANEL panel = m_PanelList[(unsigned short)i].m_pPanel;
		vgui2::g_pIVgui->DPrintf2( "\tpanel '%s' of type '%s' leaked\n",
				vgui2::g_pIPanel->GetName( panel ), ( (vgui2::VPanel*)panel )->GetClassName() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: initializes internal vgui interfaces
//-----------------------------------------------------------------------------
bool CVGui::Init( CreateInterfaceFn* factoryList, int numFactories )
{
	if ( m_bInitialized )
	{
		return true;
	}

#if defined(__APPLE__)
    if (m_nativeFrameDepth || m_InDispatcher || m_PanelList.Count()) {
        return false;
    }
    m_nativeOwner = pthread_self();
    m_nativeOwnerSet = true;
    m_nativeSealed = false;
    m_bInitialized = vgui2::VGui_InternalLoadInterfaces(factoryList, numFactories);
    return m_bInitialized;
#else
	m_bInitialized = true;
	return vgui2::VGui_InternalLoadInterfaces( factoryList, numFactories );
#endif
}

vgui2::HContext CVGui::CreateContext()
{
	vgui2::HContext context = m_Contexts.AddToTail();
	m_Contexts[(unsigned short)context].m_hInputContext = vgui2::g_pInput->CreateInputContext();
	return context;
}

void CVGui::AssociatePanelWithContext( vgui2::HContext context, vgui2::VPANEL pRoot )
{
	ASSERT_AT( context != DEFAULT_VGUI_CONTEXT, 360 );
	vgui2::g_pInput->AssociatePanelWithInputContext( m_Contexts[(unsigned short)context].m_hInputContext, pRoot );
}

vgui2::VPANEL CVGui::AllocPanel()
{
	vgui2::VPanel* panel = new vgui2::VPanel;
	PanelCreated( panel );
	return (vgui2::VPANEL)panel;
}

#include "panel_handles_impl.h"

//-----------------------------------------------------------------------------
// Purpose: Called whenever a panel is constructed
//-----------------------------------------------------------------------------
void CVGui::PanelCreated( vgui2::VPanel* panel )
{
	vgui2::SerialPanel_t slot;
	slot.m_iSerialNumber = m_iNextSerialNumber++;
	slot.m_pPanel = (vgui2::VPANEL)panel;

	unsigned short listEntry = m_PanelList.AddToTail();
	m_PanelList[listEntry] = slot;
	panel->SetListEntry( listEntry );
	vgui2::g_pSurface->AddPanel( (vgui2::VPANEL)panel );
}

//-----------------------------------------------------------------------------
// Purpose: instantly stops the app from pointing to the focus'd object
//			used when an object is being deleted
//-----------------------------------------------------------------------------
void CVGui::PanelDeleted( vgui2::VPanel* focus )
{
	ASSERT_AT( focus, 564 );
	vgui2::g_pSurface->ReleasePanel( (vgui2::VPANEL)focus );
	vgui2::g_pInput->PanelDeleted( (vgui2::VPANEL)focus );

	unsigned short index = focus->GetListEntry();
	ASSERT_AT( m_PanelList.IsValidIndex(index), 571 );
	if ( m_PanelList.IsValidIndex( index ) )
	{
		m_PanelList.Remove( index );
	}

	focus->SetListEntry( m_PanelList.InvalidIndex() );
	// remove from tick signal dar
	RemoveTickSignal( (vgui2::VPANEL)focus );
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : panel - 
//-----------------------------------------------------------------------------
void CVGui::RemoveTickSignal( vgui2::VPANEL panel )
{
	for ( int i = 0; i < m_TickSignalVec.Count(); i++ )
	{
		Tick_t* tick = m_TickSignalVec[i];
		if ( tick->panel == panel )
		{
			m_TickSignalVec.Remove( i );
			delete tick;
			return;
		}
	}
}

void CVGui::DPrintf( const char* format, ... )
{
	char buf[MAX_DEBUG_MESSAGE];
	va_list argptr;

	va_start( argptr, format );
    vsnprintf( buf, sizeof( buf ), format, argptr );
	va_end( argptr );
#ifdef _WIN32
	OutputDebugStringA( buf );
#else
	fputs( buf, stderr );
#endif
}

void CVGui::DPrintf2( const char* format, ... )
{
	char buf[MAX_DEBUG_MESSAGE];
	static int ctr = 0;
	va_list argptr;

	sprintf( buf, "%d:", ctr++ );
	va_start( argptr, format );
    const size_t prefixLength = strlen( buf );
    vsnprintf( &buf[prefixLength], sizeof( buf ) - prefixLength, format, argptr );
	va_end( argptr );
#ifdef _WIN32
	OutputDebugStringA( buf );
#else
	fputs( buf, stderr );
#endif
}

void CVGui::Shutdown() {
    DestroyAllContexts();
    ClearMessageQueues();
#if defined(__APPLE__)
    m_bInitialized = false;
    m_bRunning = false;
#endif
}

void CVGui::Start()
{
	m_bRunning = true;
}

void CVGui::Stop()
{
	m_bRunning = false;
}

bool CVGui::IsRunning()
{
	return m_bRunning;
}

void CVGui::RunFrame()
{
#if defined(__APPLE__)
    if (m_nativeSealed) {
        return;
    }
    ++m_nativeFrameDepth;
    struct FrameScope {
        unsigned int& depth;
        ~FrameScope() {
            --depth;
        }
    } frameScope{m_nativeFrameDepth};
#endif
	vgui2::g_pSurface->RunFrame();
	vgui2::g_pSystem->RunFrame();

	int cursorX;
	int cursorY;
	vgui2::g_pInput->GetCursorPos( cursorX, cursorY );
	vgui2::g_pInput->UpdateMouseFocus( cursorX, cursorY );
	vgui2::g_pInput->RunFrame();

	DispatchMessages();

    const double now = vgui2::g_pSystem->GetCurrentTime();
	for ( int i = m_TickSignalVec.Count() - 1; i >= 0; --i )
	{
		Tick_t* tick = m_TickSignalVec[i];
		if ( !tick->panel )
		{
			m_TickSignalVec.Remove( i );
			delete tick;
			continue;
		}

		if ( tick->interval != 0 )
		{
            if (now < tick->nextTickTime) {
                continue;
            }

            tick->nextTickTime = now + tick->interval / MillisecondsPerSecond;
		}

		PostMessage( tick->panel, new KeyValues( "Tick" ), 0, 0.0f );
	}

	vgui2::VPANEL embedded = vgui2::g_pSurface->GetEmbeddedPanel();
	vgui2::g_pSurface->SolveTraverse( embedded, false );
	vgui2::g_pSurface->ApplyChanges();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CVGui::ShutdownMessage( unsigned int shutdownID )
{
	vgui2::VPanel* embedded = (vgui2::VPanel*)vgui2::g_pSurface->GetEmbeddedPanel();

	for ( int i = 0; i < embedded->GetChildCount(); ++i )
	{
		KeyValues* params = new KeyValues( "ShutdownRequest", "id", shutdownID );
		vgui2::g_pIVgui->PostMessage( (vgui2::VPANEL)embedded->GetChild( i ), params, 0, 0.0f );
	}

	KeyValues* params = new KeyValues( "ShutdownRequest", "id", shutdownID );
	vgui2::g_pIVgui->PostMessage( (vgui2::VPANEL)embedded, params, 0, 0.0f );
}

void CVGui::FreePanel( vgui2::VPANEL panel )
{
	PanelDeleted( (vgui2::VPanel*)panel );
	delete (vgui2::VPanel*)panel;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CVGui::MarkPanelForDeletion( vgui2::VPANEL panel )
{
	PostMessage( panel, new KeyValues( "Delete" ), 0, 0.0f );
}

//-----------------------------------------------------------------------------
// Purpose: Adds the panel to a tick signal list, so the panel receives a message every frame
// Input  : *panel - 
//-----------------------------------------------------------------------------
void CVGui::AddTickSignal( vgui2::VPANEL panel, int intervalMilliseconds )
{
	// See if it's already in list
	int count = m_TickSignalVec.Count();
	for ( int i = 0; i < count; ++i )
	{
		Tick_t* existing = m_TickSignalVec[i];
		if ( existing->panel == panel )
		{
			existing->interval = intervalMilliseconds;
            existing->nextTickTime = vgui2::g_pSystem->GetCurrentTime() +
                intervalMilliseconds / MillisecondsPerSecond;
			return;
		}
	}

	Tick_t* tick = new Tick_t;
	tick->panel = panel;
	tick->interval = intervalMilliseconds;
    tick->nextTickTime = vgui2::g_pSystem->GetCurrentTime() + intervalMilliseconds / MillisecondsPerSecond;

	vgui2::VPanel* vp = (vgui2::VPanel*)panel;
	const char* panelName = vp->Client()->GetName();
	if ( panelName[0] )
	{
		panelName = vp->Client()->GetName();
	}
	else
	{
		panelName = vp->Client()->GetClassName();
	}

	strncpy( tick->panelname, panelName, sizeof( tick->panelname ) );
	m_TickSignalVec.AddToTail( tick );
}

void CVGui::PostMessage( vgui2::VPANEL target, KeyValues* params, vgui2::VPANEL from, float delaySeconds )
{
	if ( !target )
	{
		if ( params )
		{
			params->deleteThis();
		}
		return;
	}

	MessageItem_t message;
	message._messageTo = vgui2::g_pIVgui->PanelToHandle( target );
	message._params = params;
	ASSERT_AT( params->GetName(), 776 );
	message._from = vgui2::g_pIVgui->PanelToHandle( from );
    message._arrivalTime = 0.0;
	message._messageID = m_iCurrentMessageID++;

	/* message debug code
	//if ( stricmp(messageItem._params->GetName(),"CursorMoved") && stricmp(messageItem._params->GetName(),"KeyFocusTicked"))
	{
		ivgui()->DPrintf2( "posting( %s -- %i )\n", messageItem._params->GetName(), messageItem._messageID );
	}
	*/

	// add the message to the correct message queue
	if ( delaySeconds > 0.0f )
	{
        message._arrivalTime = vgui2::g_pSystem->GetCurrentTime() + delaySeconds;
		m_DelayedMessageQueue.Insert( message );
	}
	else if ( m_InDispatcher )
	{
		m_SecondaryQueue.AddToTail( message );
	}
	else
	{
		m_MessageQueue.AddToTail( message );
	}
}

void CVGui::DestroyContext( vgui2::HContext context )
{
	ASSERT_AT( context != DEFAULT_VGUI_CONTEXT, 319 );

	if ( m_hContext == context )
	{
		ActivateContext( DEFAULT_VGUI_CONTEXT );
	}

	vgui2::g_pInput->DestroyInputContext( m_Contexts[(unsigned short)context].m_hInputContext );
	m_Contexts.Remove( (unsigned short)context );
}

void CVGui::ActivateContext( vgui2::HContext context )
{
#pragma warning( push )
#pragma warning( disable : 4244 )
	ASSERT_AT( (context == DEFAULT_VGUI_CONTEXT) || m_Contexts.IsValidIndex(context), 371 );
#pragma warning( pop )

	if ( m_hContext == context )
	{
		return;
	}

	DispatchMessages();
	m_hContext = context;

	if ( context == DEFAULT_VGUI_CONTEXT )
	{
		vgui2::g_pInput->ActivateInputContext( m_DefaultContext.m_hInputContext );
	}
	else
	{
		vgui2::g_pInput->ActivateInputContext( m_Contexts[(unsigned short)context].m_hInputContext );
		vgui2::g_pInput->RunFrame();
	}
}

void CVGui::SetSleep( bool state )
{
	m_bDoSleep = state;
}

bool CVGui::GetShouldVGuiControlSleep()
{
	return m_bDoSleep;
}

//-----------------------------------------------------------------------------
// Purpose: message pump
//			loops through and sends all active messages
//			note that more messages may be posted during the process
//-----------------------------------------------------------------------------
bool CVGui::DispatchMessages()
{
    const double now = vgui2::g_pSystem->GetCurrentTime();
	m_InDispatcher = true;

	bool doneWork = m_MessageQueue.Count() > 12;
	bool bUsingDelayedQueue = m_DelayedMessageQueue.Count() > 0;

	while ( m_MessageQueue.Count() > 0 || m_SecondaryQueue.Count() > 0 || bUsingDelayedQueue )
	{
		const MessageItem_t* messageItem = NULL;
		int messageIndex = 0;
		bool fromSecondary = false;

		if ( m_SecondaryQueue.Count() > 0 )
		{
			doneWork = true;
			fromSecondary = true;
			messageIndex = m_SecondaryQueue.Head();
			messageItem = &m_SecondaryQueue[(short)messageIndex];
		}
		else if ( bUsingDelayedQueue )
		{
			if ( m_DelayedMessageQueue.Count() > 0 )
			{
				messageItem = &m_DelayedMessageQueue.ElementAtHead();
			}

            if (!messageItem || messageItem->_arrivalTime > now) {
                // No more delayed messages are due. Continue with the ordinary queue.
                bUsingDelayedQueue = false;
                continue;
            }
		}
		else
		{
			messageIndex = m_MessageQueue.Head();
			messageItem = &m_MessageQueue[(short)messageIndex];
		}

		// message debug code 
		/*	
		char qname[20] = "Primary";
		if (bUsingSecondaryQueue)
			strcpy(qname, "Secondary");
		
		if (strcmp(messageItem->_params->GetName(), "Tick")
			&& strcmp(messageItem->_params->GetName(), "MouseFocusTicked") 
			&& strcmp(messageItem->_params->GetName(), "KeyFocusTicked")
			&& strcmp(messageItem->_params->GetName(), "CursorMoved"))
		{
			if (!stricmp(messageItem->_params->GetName(), "command"))
			{
				ivgui()->DPrintf2( "%s Queue dispatching command( %s, %s -- %i )\n", qname, messageItem->_params->GetName(), messageItem->_params->GetString("command"), messageItem->_messageID );
			}
			else
			{
				ivgui()->DPrintf2( "%s Queue dispatching( %s -- %i )\n", qname ,messageItem->_params->GetName(), messageItem->_messageID );
			}
		}
	*/

		// send it
		KeyValues* params = messageItem->_params;
		vgui2::VPANEL messageTo = vgui2::g_pIVgui->HandleToPanel( messageItem->_messageTo );
		if ( messageTo )
		{
			vgui2::VPANEL from = vgui2::g_pIVgui->HandleToPanel( messageItem->_from );
			( (vgui2::VPanel*)messageTo )->SendMessage( params, from );
		}

		// free the keyvalues memory
		// we can't reference the messageItem pointer anymore since the queue might have moved in memory
		if ( params )
		{
			params->deleteThis();
		}

		// remove it from the queue
		if ( fromSecondary )
		{
			m_SecondaryQueue.Remove( (short)messageIndex );
		}
		else if ( bUsingDelayedQueue )
		{
			m_DelayedMessageQueue.RemoveAtHead();
		}
		else
		{
			m_MessageQueue.Remove( (short)messageIndex );
		}
	}

	m_InDispatcher = false;
	return doneWork;
}

void CVGui::ClearMessageQueues()
{
	ASSERT_AT( !m_InDispatcher, 825 );

	for ( int i = m_MessageQueue.Head(); i != m_MessageQueue.InvalidIndex(); i = m_MessageQueue.Next( (short)i ) )
	{
		if ( m_MessageQueue[(short)i]._params )
		{
			m_MessageQueue[(short)i]._params->deleteThis();
		}
	}
	m_MessageQueue.RemoveAll();

	for ( int i = m_SecondaryQueue.Head(); i != m_SecondaryQueue.InvalidIndex();
			i = m_SecondaryQueue.Next( (short)i ) )
	{
		if ( m_SecondaryQueue[(short)i]._params )
		{
			m_SecondaryQueue[(short)i]._params->deleteThis();
		}
	}
	m_SecondaryQueue.RemoveAll();

	while ( m_DelayedMessageQueue.Count() > 0 )
	{
		if ( m_DelayedMessageQueue.ElementAtHead()._params )
		{
			m_DelayedMessageQueue.ElementAtHead()._params->deleteThis();
		}
		m_DelayedMessageQueue.RemoveAtHead();
	}
}

void CVGui::DestroyAllContexts()
{
	unsigned short next;
	for ( unsigned short context = m_Contexts.Head(); context != m_Contexts.InvalidIndex(); context = next )
	{
		next = m_Contexts.Next( context );
		DestroyContext( context );
	}
}

namespace vgui2
{

void vgui_strcpy( char* dst, int dstLen, const char* src )
{
	ASSERT_AT( dst!=null, 941 );
	ASSERT_AT( dstLen>=0, 942 );
	ASSERT_AT( src!=null, 943 );

	const size_t sourceLength = strlen(src);
    const int length = sourceLength >= static_cast<size_t>(dstLen) ? dstLen : static_cast<int>(sourceLength) + 1;

	memcpy( dst, src, length - 1 );
	dst[length - 1] = 0;
}

}

#if defined(__APPLE__)
cse::vgui_completion::Result CVGui::FinishNativeClient(const void* selectedSurface) noexcept {
    using cse::vgui_completion::Result;
    if (!pthread_main_np() || (m_nativeOwnerSet && !pthread_equal(m_nativeOwner, pthread_self()))
        || m_nativeFrameDepth || m_InDispatcher) {
        return Result::Busy;
    }
    if (m_nativeSealed) {
        return Result::Complete;
    }
    if (vgui2::g_pSurface != selectedSurface) {
        return Result::ForeignOwner;
    }
    // The real GameUI/client/root owners must finish their serial deletion first.
    // A remaining detached panel or queued callback is not ours to delete blindly.
    if (m_PanelList.Count() || m_TickSignalVec.Count() || m_MessageQueue.Count()
        || m_SecondaryQueue.Count() || m_DelayedMessageQueue.Count()) {
        return Result::Busy;
    }
    DestroyAllContexts();
    if (m_Contexts.Count()) {
        return Result::Busy;
    }
    // The system's dialog configuration tree uses the current KeyValues allocator.
    vgui2::g_pSystem->Shutdown();
    m_bRunning = false;
    m_bInitialized = false;
    m_nativeSealed = true;
    vgui2::g_pSurface = nullptr;
    vgui2::g_pFileSystem = nullptr;
    vgui2::g_pIPanel = nullptr;
    vgui2::g_pLocalize = nullptr;
    g_pKeyValues = nullptr;
    return Result::Complete;
}

namespace {
cse::vgui_completion::Result FinishNativeVguiClient(const void* surface) noexcept {
    return g_VGui.FinishNativeClient(surface);
}
}
extern "C" __attribute__((visibility("default"))) const cse::vgui_completion::Api CseNativeVguiCompletionV1 = {
    sizeof(cse::vgui_completion::Api), cse::vgui_completion::Version, FinishNativeVguiClient
};
#endif

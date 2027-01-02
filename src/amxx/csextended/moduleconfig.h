#ifndef CSEXTENDED_MODULECONFIG_H
#define CSEXTENDED_MODULECONFIG_H

#define MODULE_NAME "csextended"
#define MODULE_VERSION CSE_AMXX_MODULE_VERSION
#define MODULE_AUTHOR "baarsik"
#define MODULE_URL "https://github.com/baarsik/CounterStrikeExtended"
#define MODULE_LOGTAG "CSEXTENDED"
#define MODULE_LIBRARY "csextended"
#define MODULE_LIBCLASS ""
#ifdef CSE_AMXX_MODULE_DATE
#define MODULE_DATE CSE_AMXX_MODULE_DATE
#else
#define MODULE_DATE __DATE__
#endif
#define USE_METAMOD
#define NO_ALLOC_OVERRIDES
#define FN_AMXX_CHECKGAME CseCheckGame
#define FN_AMXX_PLUGINSLOADED CsePluginsLoaded
#define FN_AMXX_PLUGINSUNLOADING CsePluginsUnloading
#define FN_META_DETACH CseDetach
#define FN_DispatchKeyValue CseKeyValue
#define FN_ServerActivate CseServerActivate
#define FN_ServerActivate_Post CseServerActivated
#define FN_ServerDeactivate CseServerDeactivate
#define FN_StartFrame_Post CseStartFrame
#define FN_ClientPutInServer_Post CseClientEnter
#define FN_ClientDisconnect CseClientLeave
#define FN_ClientConnect CseClientConnect
#define FN_ClientCommand CseClientCommand
#define FN_CvarValue2 CseCvarReply
#define FN_RegUserMsg_Post CseUserMessageRegistered
#define FN_MessageBegin CseMessageBegin
#define FN_MessageEnd_Post CseMessageEnd
#define FN_WriteByte CseWriteByte
#define FN_WriteShort CseWriteShort
#define FN_WriteCoord CseWriteCoord
#define FN_WriteString CseWriteString

#endif

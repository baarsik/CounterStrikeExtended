// What message_tests.cpp puts in the place of the join and of the extended features. join_tests.cpp runs them.
#include "fixture.h"

const char* Info_ValueForKey( const char*, const char* ) {
    return "";
}

void CL_RegisterResources( sizebuf_t* ) {
    ++fixture::registrations;
}

qboolean CL_PrecacheResources() {
    return true;
}

void CL_SetCsePolicy( const char* text, const char* fogLine ) {
    fixture::policies.emplace_back( text );
    fixture::fogLines.emplace_back( fogLine );
}

const char* CL_CseLeaveReason() {
    return fixture::leaveReason.empty() ? nullptr : fixture::leaveReason.c_str();
}

void CL_SetCseServerinfo( const char* info ) {
    fixture::serverinfos.emplace_back( info );
}

void CL_AllowAllCseFeatures() {
    ++fixture::allowAllCalls;
}

void CL_ClearState( qboolean ) {
    // The production function also resets what is allowed.
    fixture::allowAllCalls = 0;
}

void CL_Disconnect() {}

#ifndef USERMSG_H
#define USERMSG_H

// Layout of the world module's user message registration, as defined by HLTV/Core/private/engine/usermsg.h.
// IWorld::GetUserMsg returns entries the core module owns, so the fields and their order must stay identical.
struct _UserMsg {
    static constexpr int NameBytes = 16;

    int iMsg;
    int iSize;
    char szName[NameBytes];
    _UserMsg* next;
    void* pfn;
};

#endif

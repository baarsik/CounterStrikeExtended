#pragma once

// A table in the format of delta.lst that uses every kind of field. A server sends such a description of each
// structure before it sends the structure. The saved inputs depend on the order of the fields.
constexpr char DeltaTable[] = R"(
clientdata_t none {
    DEFINE_DELTA( origin[0], DT_SIGNED | DT_FLOAT, 21, 128.0 ),
    DEFINE_DELTA( velocity[0], DT_SIGNED | DT_FLOAT, 16, 8.0 ),
    DEFINE_DELTA( flags, DT_INTEGER, 32, 1.0 ),
    DEFINE_DELTA( weapons, DT_INTEGER, 32, 1.0 ),
    DEFINE_DELTA( health, DT_SIGNED | DT_FLOAT, 10, 1.0 ),
    DEFINE_DELTA( punchangle[0], DT_SIGNED | DT_FLOAT, 21, 128.0 ),
    DEFINE_DELTA( bInDuck, DT_INTEGER, 1, 1.0 ),
    DEFINE_DELTA( m_flNextAttack, DT_FLOAT | DT_SIGNED, 22, 1000.0 ),
    DEFINE_DELTA( physinfo, DT_STRING, 1, 1.0 ),
    DEFINE_DELTA( iuser1, DT_INTEGER, 3, 1.0 ),
    DEFINE_DELTA( iuser2, DT_INTEGER, 6, 1.0 )
}
weapon_data_t none {
    DEFINE_DELTA( m_iId, DT_INTEGER, 5, 1.0 ),
    DEFINE_DELTA( m_iClip, DT_SIGNED | DT_INTEGER, 10, 1.0 ),
    DEFINE_DELTA( m_flNextPrimaryAttack, DT_FLOAT | DT_SIGNED, 22, 1000.0 ),
    DEFINE_DELTA( m_fInReload, DT_INTEGER, 1, 1.0 )
}
usercmd_t none {
    DEFINE_DELTA( lerp_msec, DT_SHORT, 9, 1.0 ),
    DEFINE_DELTA( msec, DT_BYTE, 8, 1.0 ),
    DEFINE_DELTA( viewangles[1], DT_ANGLE, 16, 1.0 ),
    DEFINE_DELTA( viewangles[0], DT_ANGLE, 16, 1.0 ),
    DEFINE_DELTA( buttons, DT_SHORT, 16, 1.0 ),
    DEFINE_DELTA( forwardmove, DT_SIGNED | DT_FLOAT, 12, 1.0 ),
    DEFINE_DELTA( lightlevel, DT_BYTE, 8, 1.0 ),
    DEFINE_DELTA( impact_position[0], DT_SIGNED | DT_FLOAT, 16, 8.0 ),
    DEFINE_DELTA( impulse, DT_BYTE, 8, 1.0 ),
    DEFINE_DELTA( sidemove, DT_SIGNED | DT_FLOAT, 12, 1.0 ),
    DEFINE_DELTA( upmove, DT_SIGNED | DT_FLOAT, 12, 1.0 ),
    DEFINE_DELTA( impact_index, DT_INTEGER, 6, 1.0 )
}
entity_state_t none {
    DEFINE_DELTA( animtime, DT_TIMEWINDOW_8, 8, 1.0 ),
    DEFINE_DELTA( frame, DT_FLOAT, 10, 4.0 ),
    DEFINE_DELTA( origin[0], DT_SIGNED | DT_FLOAT, 16, 8.0 ),
    DEFINE_DELTA( angles[0], DT_ANGLE, 16, 1.0 ),
    DEFINE_DELTA( modelindex, DT_INTEGER, 10, 1.0 ),
    DEFINE_DELTA( sequence, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( movetype, DT_INTEGER, 4, 1.0 ),
    DEFINE_DELTA( solid, DT_SHORT, 3, 1.0 ),
    DEFINE_DELTA( mins[0], DT_SIGNED | DT_FLOAT, 16, 8.0 ),
    DEFINE_DELTA( maxs[0], DT_SIGNED | DT_FLOAT, 16, 8.0 ),
    DEFINE_DELTA( effects, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( aiment, DT_INTEGER, 11, 1.0 ),
    DEFINE_DELTA( owner, DT_INTEGER, 11, 1.0 ),
    DEFINE_DELTA( rendermode, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( renderamt, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( renderfx, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( rendercolor.r, DT_BYTE, 8, 1.0 ),
    DEFINE_DELTA( controller[0], DT_BYTE, 8, 1.0 ),
    DEFINE_DELTA( blending[0], DT_BYTE, 8, 1.0 ),
    DEFINE_DELTA_POST( framerate, DT_SIGNED | DT_FLOAT, 8, 16.0, 1.0 ),
    DEFINE_DELTA( impacttime, DT_TIMEWINDOW_BIG, 13, 100.0 ),
    DEFINE_DELTA( skin, DT_SHORT | DT_SIGNED, 9, 1.0 )
}
entity_state_player_t none {
    DEFINE_DELTA( animtime, DT_TIMEWINDOW_8, 8, 1.0 ),
    DEFINE_DELTA( origin[0], DT_SIGNED | DT_FLOAT, 18, 32.0 ),
    DEFINE_DELTA( angles[1], DT_ANGLE, 16, 1.0 ),
    DEFINE_DELTA( gaitsequence, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( modelindex, DT_INTEGER, 10, 1.0 ),
    DEFINE_DELTA( movetype, DT_INTEGER, 4, 1.0 ),
    DEFINE_DELTA( solid, DT_SHORT, 3, 1.0 ),
    DEFINE_DELTA( effects, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( usehull, DT_INTEGER, 3, 1.0 ),
    DEFINE_DELTA( weaponmodel, DT_INTEGER, 10, 1.0 ),
    DEFINE_DELTA( colormap, DT_INTEGER, 16, 1.0 ),
    DEFINE_DELTA( spectator, DT_INTEGER, 1, 1.0 )
}
custom_entity_state_t none {
    DEFINE_DELTA( rendermode, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( origin[0], DT_SIGNED | DT_FLOAT, 17, 8.0 ),
    DEFINE_DELTA( angles[0], DT_SIGNED | DT_FLOAT, 17, 8.0 ),
    DEFINE_DELTA( sequence, DT_INTEGER, 16, 1.0 ),
    DEFINE_DELTA( skin, DT_INTEGER, 16, 1.0 ),
    DEFINE_DELTA( modelindex, DT_INTEGER, 16, 1.0 ),
    DEFINE_DELTA( scale, DT_FLOAT, 8, 1.0 ),
    DEFINE_DELTA( body, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( renderamt, DT_INTEGER, 8, 1.0 ),
    DEFINE_DELTA( frame, DT_FLOAT, 8, 1.0 ),
    DEFINE_DELTA( animtime, DT_FLOAT, 8, 1.0 )
}
event_t none {
    DEFINE_DELTA( entindex, DT_INTEGER, 11, 1.0 ),
    DEFINE_DELTA( bparam1, DT_INTEGER, 1, 1.0 ),
    DEFINE_DELTA( bparam2, DT_INTEGER, 1, 1.0 ),
    DEFINE_DELTA( ducking, DT_INTEGER, 1, 1.0 ),
    DEFINE_DELTA( origin[0], DT_SIGNED | DT_FLOAT, 26, 8192.0 ),
    DEFINE_DELTA( angles[0], DT_SIGNED | DT_FLOAT, 19, 1024.0 ),
    DEFINE_DELTA( iparam1, DT_SIGNED | DT_INTEGER, 16, 1.0 ),
    DEFINE_DELTA( fparam1, DT_SIGNED | DT_FLOAT, 20, 100.0 )
}
)";

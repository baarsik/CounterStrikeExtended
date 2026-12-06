#ifndef CSE_LEGACY_NETWORK_LAYOUTS_H
#define CSE_LEGACY_NETWORK_LAYOUTS_H

// Stock Win32 layouts of the delta-encoded network structures.
//
// A server sends every delta field's byte offset and size in svc_deltadescription, and both sides
// encode and decode these structures at exactly those offsets. Stock servers and clients are 32-bit
// builds, so every architecture must keep these Win32 member offsets, member types and sizes to stay
// compatible with them. The values are the i686-pc-windows-msvc record layout of the stock headers.
// Never update a value to follow a header change: restore the header instead.
//
// Include after entity_state.h (which provides clientdata_t and weapon_data_t), usercmd.h and event_args.h.

#include <cstddef>
#include <type_traits>

#define CSE_PIN_NETWORK_SIZE(type, bytes) \
    static_assert(sizeof(type) == (bytes), #type " must keep its stock Win32 size")
#define CSE_PIN_NETWORK_FIELD(type, field, memberType, offset) \
    static_assert(offsetof(type, field) == (offset), #type "::" #field " must keep its stock Win32 offset"); \
    static_assert(std::is_same<decltype(type::field), memberType>::value, \
        #type "::" #field " must keep its stock member type")

CSE_PIN_NETWORK_SIZE(color24, 3);
CSE_PIN_NETWORK_FIELD(color24, r, byte, 0);
CSE_PIN_NETWORK_FIELD(color24, g, byte, 1);
CSE_PIN_NETWORK_FIELD(color24, b, byte, 2);

CSE_PIN_NETWORK_SIZE(entity_state_t, 340);
CSE_PIN_NETWORK_FIELD(entity_state_t, entityType, int, 0);
CSE_PIN_NETWORK_FIELD(entity_state_t, number, int, 4);
CSE_PIN_NETWORK_FIELD(entity_state_t, msg_time, float, 8);
CSE_PIN_NETWORK_FIELD(entity_state_t, messagenum, int, 12);
CSE_PIN_NETWORK_FIELD(entity_state_t, origin, vec3_t, 16);
CSE_PIN_NETWORK_FIELD(entity_state_t, angles, vec3_t, 28);
CSE_PIN_NETWORK_FIELD(entity_state_t, modelindex, int, 40);
CSE_PIN_NETWORK_FIELD(entity_state_t, sequence, int, 44);
CSE_PIN_NETWORK_FIELD(entity_state_t, frame, float, 48);
CSE_PIN_NETWORK_FIELD(entity_state_t, colormap, int, 52);
CSE_PIN_NETWORK_FIELD(entity_state_t, skin, short, 56);
CSE_PIN_NETWORK_FIELD(entity_state_t, solid, short, 58);
CSE_PIN_NETWORK_FIELD(entity_state_t, effects, int, 60);
CSE_PIN_NETWORK_FIELD(entity_state_t, scale, float, 64);
CSE_PIN_NETWORK_FIELD(entity_state_t, eflags, byte, 68);
CSE_PIN_NETWORK_FIELD(entity_state_t, rendermode, int, 72);
CSE_PIN_NETWORK_FIELD(entity_state_t, renderamt, int, 76);
CSE_PIN_NETWORK_FIELD(entity_state_t, rendercolor, color24, 80);
CSE_PIN_NETWORK_FIELD(entity_state_t, renderfx, int, 84);
CSE_PIN_NETWORK_FIELD(entity_state_t, movetype, int, 88);
CSE_PIN_NETWORK_FIELD(entity_state_t, animtime, float, 92);
CSE_PIN_NETWORK_FIELD(entity_state_t, framerate, float, 96);
CSE_PIN_NETWORK_FIELD(entity_state_t, body, int, 100);
CSE_PIN_NETWORK_FIELD(entity_state_t, controller, byte[4], 104);
CSE_PIN_NETWORK_FIELD(entity_state_t, blending, byte[4], 108);
CSE_PIN_NETWORK_FIELD(entity_state_t, velocity, vec3_t, 112);
CSE_PIN_NETWORK_FIELD(entity_state_t, mins, vec3_t, 124);
CSE_PIN_NETWORK_FIELD(entity_state_t, maxs, vec3_t, 136);
CSE_PIN_NETWORK_FIELD(entity_state_t, aiment, int, 148);
CSE_PIN_NETWORK_FIELD(entity_state_t, owner, int, 152);
CSE_PIN_NETWORK_FIELD(entity_state_t, friction, float, 156);
CSE_PIN_NETWORK_FIELD(entity_state_t, gravity, float, 160);
CSE_PIN_NETWORK_FIELD(entity_state_t, team, int, 164);
CSE_PIN_NETWORK_FIELD(entity_state_t, playerclass, int, 168);
CSE_PIN_NETWORK_FIELD(entity_state_t, health, int, 172);
CSE_PIN_NETWORK_FIELD(entity_state_t, spectator, qboolean, 176);
CSE_PIN_NETWORK_FIELD(entity_state_t, weaponmodel, int, 180);
CSE_PIN_NETWORK_FIELD(entity_state_t, gaitsequence, int, 184);
CSE_PIN_NETWORK_FIELD(entity_state_t, basevelocity, vec3_t, 188);
CSE_PIN_NETWORK_FIELD(entity_state_t, usehull, int, 200);
CSE_PIN_NETWORK_FIELD(entity_state_t, oldbuttons, int, 204);
CSE_PIN_NETWORK_FIELD(entity_state_t, onground, int, 208);
CSE_PIN_NETWORK_FIELD(entity_state_t, iStepLeft, int, 212);
CSE_PIN_NETWORK_FIELD(entity_state_t, flFallVelocity, float, 216);
CSE_PIN_NETWORK_FIELD(entity_state_t, fov, float, 220);
CSE_PIN_NETWORK_FIELD(entity_state_t, weaponanim, int, 224);
CSE_PIN_NETWORK_FIELD(entity_state_t, startpos, vec3_t, 228);
CSE_PIN_NETWORK_FIELD(entity_state_t, endpos, vec3_t, 240);
CSE_PIN_NETWORK_FIELD(entity_state_t, impacttime, float, 252);
CSE_PIN_NETWORK_FIELD(entity_state_t, starttime, float, 256);
CSE_PIN_NETWORK_FIELD(entity_state_t, iuser1, int, 260);
CSE_PIN_NETWORK_FIELD(entity_state_t, iuser2, int, 264);
CSE_PIN_NETWORK_FIELD(entity_state_t, iuser3, int, 268);
CSE_PIN_NETWORK_FIELD(entity_state_t, iuser4, int, 272);
CSE_PIN_NETWORK_FIELD(entity_state_t, fuser1, float, 276);
CSE_PIN_NETWORK_FIELD(entity_state_t, fuser2, float, 280);
CSE_PIN_NETWORK_FIELD(entity_state_t, fuser3, float, 284);
CSE_PIN_NETWORK_FIELD(entity_state_t, fuser4, float, 288);
CSE_PIN_NETWORK_FIELD(entity_state_t, vuser1, vec3_t, 292);
CSE_PIN_NETWORK_FIELD(entity_state_t, vuser2, vec3_t, 304);
CSE_PIN_NETWORK_FIELD(entity_state_t, vuser3, vec3_t, 316);
CSE_PIN_NETWORK_FIELD(entity_state_t, vuser4, vec3_t, 328);

CSE_PIN_NETWORK_SIZE(clientdata_t, 476);
CSE_PIN_NETWORK_FIELD(clientdata_t, origin, vec3_t, 0);
CSE_PIN_NETWORK_FIELD(clientdata_t, velocity, vec3_t, 12);
CSE_PIN_NETWORK_FIELD(clientdata_t, viewmodel, int, 24);
CSE_PIN_NETWORK_FIELD(clientdata_t, punchangle, vec3_t, 28);
CSE_PIN_NETWORK_FIELD(clientdata_t, flags, int, 40);
CSE_PIN_NETWORK_FIELD(clientdata_t, waterlevel, int, 44);
CSE_PIN_NETWORK_FIELD(clientdata_t, watertype, int, 48);
CSE_PIN_NETWORK_FIELD(clientdata_t, view_ofs, vec3_t, 52);
CSE_PIN_NETWORK_FIELD(clientdata_t, health, float, 64);
CSE_PIN_NETWORK_FIELD(clientdata_t, bInDuck, int, 68);
CSE_PIN_NETWORK_FIELD(clientdata_t, weapons, int, 72);
CSE_PIN_NETWORK_FIELD(clientdata_t, flTimeStepSound, int, 76);
CSE_PIN_NETWORK_FIELD(clientdata_t, flDuckTime, int, 80);
CSE_PIN_NETWORK_FIELD(clientdata_t, flSwimTime, int, 84);
CSE_PIN_NETWORK_FIELD(clientdata_t, waterjumptime, int, 88);
CSE_PIN_NETWORK_FIELD(clientdata_t, maxspeed, float, 92);
CSE_PIN_NETWORK_FIELD(clientdata_t, fov, float, 96);
CSE_PIN_NETWORK_FIELD(clientdata_t, weaponanim, int, 100);
CSE_PIN_NETWORK_FIELD(clientdata_t, m_iId, int, 104);
CSE_PIN_NETWORK_FIELD(clientdata_t, ammo_shells, int, 108);
CSE_PIN_NETWORK_FIELD(clientdata_t, ammo_nails, int, 112);
CSE_PIN_NETWORK_FIELD(clientdata_t, ammo_cells, int, 116);
CSE_PIN_NETWORK_FIELD(clientdata_t, ammo_rockets, int, 120);
CSE_PIN_NETWORK_FIELD(clientdata_t, m_flNextAttack, float, 124);
CSE_PIN_NETWORK_FIELD(clientdata_t, tfstate, int, 128);
CSE_PIN_NETWORK_FIELD(clientdata_t, pushmsec, int, 132);
CSE_PIN_NETWORK_FIELD(clientdata_t, deadflag, int, 136);
CSE_PIN_NETWORK_FIELD(clientdata_t, physinfo, char[256], 140);
CSE_PIN_NETWORK_FIELD(clientdata_t, iuser1, int, 396);
CSE_PIN_NETWORK_FIELD(clientdata_t, iuser2, int, 400);
CSE_PIN_NETWORK_FIELD(clientdata_t, iuser3, int, 404);
CSE_PIN_NETWORK_FIELD(clientdata_t, iuser4, int, 408);
CSE_PIN_NETWORK_FIELD(clientdata_t, fuser1, float, 412);
CSE_PIN_NETWORK_FIELD(clientdata_t, fuser2, float, 416);
CSE_PIN_NETWORK_FIELD(clientdata_t, fuser3, float, 420);
CSE_PIN_NETWORK_FIELD(clientdata_t, fuser4, float, 424);
CSE_PIN_NETWORK_FIELD(clientdata_t, vuser1, vec3_t, 428);
CSE_PIN_NETWORK_FIELD(clientdata_t, vuser2, vec3_t, 440);
CSE_PIN_NETWORK_FIELD(clientdata_t, vuser3, vec3_t, 452);
CSE_PIN_NETWORK_FIELD(clientdata_t, vuser4, vec3_t, 464);

CSE_PIN_NETWORK_SIZE(weapon_data_t, 88);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_iId, int, 0);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_iClip, int, 4);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_flNextPrimaryAttack, float, 8);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_flNextSecondaryAttack, float, 12);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_flTimeWeaponIdle, float, 16);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_fInReload, int, 20);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_fInSpecialReload, int, 24);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_flNextReload, float, 28);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_flPumpTime, float, 32);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_fReloadTime, float, 36);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_fAimedDamage, float, 40);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_fNextAimBonus, float, 44);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_fInZoom, int, 48);
CSE_PIN_NETWORK_FIELD(weapon_data_t, m_iWeaponState, int, 52);
CSE_PIN_NETWORK_FIELD(weapon_data_t, iuser1, int, 56);
CSE_PIN_NETWORK_FIELD(weapon_data_t, iuser2, int, 60);
CSE_PIN_NETWORK_FIELD(weapon_data_t, iuser3, int, 64);
CSE_PIN_NETWORK_FIELD(weapon_data_t, iuser4, int, 68);
CSE_PIN_NETWORK_FIELD(weapon_data_t, fuser1, float, 72);
CSE_PIN_NETWORK_FIELD(weapon_data_t, fuser2, float, 76);
CSE_PIN_NETWORK_FIELD(weapon_data_t, fuser3, float, 80);
CSE_PIN_NETWORK_FIELD(weapon_data_t, fuser4, float, 84);

CSE_PIN_NETWORK_SIZE(usercmd_t, 52);
CSE_PIN_NETWORK_FIELD(usercmd_t, lerp_msec, short, 0);
CSE_PIN_NETWORK_FIELD(usercmd_t, msec, byte, 2);
CSE_PIN_NETWORK_FIELD(usercmd_t, viewangles, vec3_t, 4);
CSE_PIN_NETWORK_FIELD(usercmd_t, forwardmove, float, 16);
CSE_PIN_NETWORK_FIELD(usercmd_t, sidemove, float, 20);
CSE_PIN_NETWORK_FIELD(usercmd_t, upmove, float, 24);
CSE_PIN_NETWORK_FIELD(usercmd_t, lightlevel, byte, 28);
CSE_PIN_NETWORK_FIELD(usercmd_t, buttons, unsigned short, 30);
CSE_PIN_NETWORK_FIELD(usercmd_t, impulse, byte, 32);
CSE_PIN_NETWORK_FIELD(usercmd_t, weaponselect, byte, 33);
CSE_PIN_NETWORK_FIELD(usercmd_t, impact_index, int, 36);
CSE_PIN_NETWORK_FIELD(usercmd_t, impact_position, vec3_t, 40);

CSE_PIN_NETWORK_SIZE(event_args_t, 72);
CSE_PIN_NETWORK_FIELD(event_args_t, flags, int, 0);
CSE_PIN_NETWORK_FIELD(event_args_t, entindex, int, 4);
CSE_PIN_NETWORK_FIELD(event_args_t, origin, float[3], 8);
CSE_PIN_NETWORK_FIELD(event_args_t, angles, float[3], 20);
CSE_PIN_NETWORK_FIELD(event_args_t, velocity, float[3], 32);
CSE_PIN_NETWORK_FIELD(event_args_t, ducking, int, 44);
CSE_PIN_NETWORK_FIELD(event_args_t, fparam1, float, 48);
CSE_PIN_NETWORK_FIELD(event_args_t, fparam2, float, 52);
CSE_PIN_NETWORK_FIELD(event_args_t, iparam1, int, 56);
CSE_PIN_NETWORK_FIELD(event_args_t, iparam2, int, 60);
CSE_PIN_NETWORK_FIELD(event_args_t, bparam1, int, 64);
CSE_PIN_NETWORK_FIELD(event_args_t, bparam2, int, 68);

#undef CSE_PIN_NETWORK_FIELD
#undef CSE_PIN_NETWORK_SIZE

#endif

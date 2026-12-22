#if !defined(CSE_DEDICATED_ENGINE)
    // Values from the server and the client DLL on an undamaged model.
    {"entity sequence", [] {
        StudioFixture fixture;
        Load(fixture.bytes);
        for (int sequence : {-1000000, -5, 2, 1000000}) {
            currententity->curstate.sequence = sequence;
            R_StudioCheckBBox();
            currententity->curstate.sequence = sequence;
            R_StudioSetupBones();
            R_StudioSaveBones();
            currententity->curstate.sequence = sequence;
            R_StudioMergeBones(model);
            currententity->curstate.sequence = sequence;
            cl.time = 1.0;
            R_StudioClientEvents();
            currententity->curstate.sequence = sequence;
            R_StudioAbsBB();
            CL_GetEstimatedFrame(currententity);
        }
    }},
    {"previous sequence", [] {
        StudioFixture fixture;
        Load(fixture.bytes);
        for (int sequence : {-1000000, -5, 2, 1000000}) {
            r_dointerp = TRUE;
            cl.time = 1.0;
            currententity->latched.sequencetime = 1.0f;
            currententity->latched.prevsequence = sequence;
            R_StudioSetupBones();
        }
    }},
    {"gait sequence", [] {
        StudioFixture fixture;
        Load(fixture.bytes);
        r_playerinfo = &cl.players[kPlayerIndex];
        for (int sequence : {-1000000, -5, 2, 1000000}) {
            r_playerinfo->gaitsequence = sequence;
            R_StudioSetupBones();
        }
        r_playerinfo = nullptr;
    }},
    {"entity frame", [] {
        StudioFixture fixture;
        Load(fixture.bytes);
        for (float frame : {-1.0e30f, 1.0e30f, std::numeric_limits<float>::quiet_NaN()}) {
            currententity->curstate.frame = frame;
            currententity->latched.prevframe = frame;
            R_StudioSetupBones();
        }
    }},
    {"entity body and body part", [] {
        StudioFixture fixture;
        fixture.At<mstudiobodyparts_t>(fixture.part).nummodels = 2;
        const int second = fixture.Add(2 * sizeof(mstudiomodel_t));
        fixture.At<mstudiobodyparts_t>(fixture.part).modelindex = second;
        fixture.Header().texturedataindex = static_cast<int>(fixture.bytes.size());
        fixture.At<mstudiotexture_t>(fixture.texture).index =
            fixture.Add(StudioFixture::kTextureSize * StudioFixture::kTextureSize + StudioFixture::kPaletteBytes);
        fixture.Header().length = static_cast<int>(fixture.bytes.size());
        Load(fixture.bytes);
        const auto* models = reinterpret_cast<const mstudiomodel_t*>(static_cast<byte*>(model->cache.data) + second);
        for (int body : {-1000001, -1, 0, 1, 1000001}) {
            currententity->curstate.body = body;
            for (int part : {-1, 0, 1, 2}) {
                R_StudioSetupModel(part);
                assert(psubmodel == models || psubmodel == models + 1);
            }
        }
    }},
    {"entity skin", [] {
        StudioFixture fixture;
        Load(fixture.bytes);
        for (int skin : {-20000, -1, 1, 20000}) {
            currententity->curstate.skin = static_cast<short>(skin);
            ExerciseClientBodies(model);
        }
        assert(meshesDrawn > 0);
    }},
    {"weapon model index", [] {
        StudioFixture fixture;
        Load(fixture.bytes);
        entity_state_t player{};
        for (int index : {-1, 1, 2, 5}) {
            slots[1].type = mod_sprite;
            player.weaponmodel = index;
            assert(!WeaponHasAttachments(&player));
        }
        Load(fixture.bytes, &slots[2]);
        player.weaponmodel = 2;
        assert(WeaponHasAttachments(&player));
    }},
    {"remapped texture", [] {
        StudioFixture fixture(4, true, "Remap1_000_100_200.bmp");
        files[model->name] = fixture.bytes;
        Load(fixture.bytes);
        ExerciseClientBodies(model);
        assert(pDM_RemapSkin[currententity->index][0] && pDM_RemapSkin[currententity->index][0]->model == model);
        assert(boundTexture == pDM_RemapSkin[currententity->index][0]->gl_index);
    }},
    {"remapped texture with bad palette entries", [] {
        for (const char* name : {"Remap1_900_999_999.bmp", "Remap1_-99_-01_000.bmp"}) {
            Reset();
            StudioFixture fixture(4, true, name);
            files[model->name] = fixture.bytes;
            Load(fixture.bytes);
            ExerciseClientBodies(model);
            assert(boundTexture == LoadedAt<mstudiotexture_t>(Loaded().textureindex).index);
        }
    }},
    {"remapped texture whose file is gone", [] {
        StudioFixture fixture(4, true, "Remap1_000_100_200.bmp");
        Load(fixture.bytes);
        ExerciseClientBodies(model);
        assert(boundTexture == LoadedAt<mstudiotexture_t>(Loaded().textureindex).index);
    }},
    {"textures in a companion file", [] {
        StudioFixture fixture(4, false);
        files["fixtureT.mdl"] = StudioFixture::Companion("Remap1_000_100_200.bmp").bytes;
        files[model->name] = fixture.bytes;
        Untouched(fixture);
        assert(meshesDrawn > 0 && slots[kSlots - 1].cache.data);
    }},
    {"companion file is missing", [] {
        StudioFixture fixture(4, false);
        LoadAndExercise(fixture.bytes);
        assert(meshesDrawn == 0 && warnings == 1);
    }},
    {"companion file is a sprite", [] {
        StudioFixture fixture(4, false);
        msprite_t sprite{};
        files["fixtureT.mdl"] = {};
        slots[kSlots - 1].type = mod_sprite;
        slots[kSlots - 1].cache.data = std::malloc(sizeof(sprite));
        std::memcpy(slots[kSlots - 1].cache.data, &sprite, sizeof(sprite));
        LoadAndExercise(fixture.bytes);
        assert(meshesDrawn == 0 && warnings == 1);
    }},
    {"companion file without textures", [] {
        StudioFixture fixture(4, false);
        files["fixtureT.mdl"] = fixture.bytes;
        LoadAndExercise(fixture.bytes);
        assert(meshesDrawn == 0);
    }},
    {"companion file with too few skins", [] {
        StudioFixture fixture(4, false);
        fixture.At<mstudiomesh_t>(fixture.mesh).skinref = 5000;
        files["fixtureT.mdl"] = StudioFixture::Companion().bytes;
        LoadAndExercise(fixture.bytes);
        assert(meshesDrawn == 0);
    }},
#endif

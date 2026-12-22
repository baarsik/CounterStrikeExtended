#pragma once
// Builds a small complete studio model in memory. Each test then changes some of its fields.
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

struct StudioFixture {
    static constexpr int kSequences = 2;
    static constexpr int kGroups = 2;
    static constexpr int kVertices = 3;
    static constexpr int kTextureSize = 8;
    static constexpr int kPaletteBytes = 768;
    static constexpr int kBlends = 9;
    static constexpr int kAnimationValueBytes = 64;

    std::vector<unsigned char> bytes;
    int bone;
    int controller;
    int hitbox;
    int sequence;
    int group;
    int animation;
    int attachment;
    int event;
    int transition;
    int part;
    int model;
    int mesh;
    int triangle;
    int vertexBone;
    int vertex;
    int normalBone;
    int normal;
    int skin;
    int texture;

    template<class T>
    T& At(int offset, int index = 0) {
        return *reinterpret_cast<T*>(bytes.data() + offset + index * static_cast<int>(sizeof(T)));
    }

    studiohdr_t& Header() {
        return At<studiohdr_t>(0);
    }

    int Add(std::size_t count) {
        constexpr std::size_t kAlignment = 4;
        while (bytes.size() % kAlignment != 0) {
            bytes.push_back(0);
        }
        const int offset = static_cast<int>(bytes.size());
        bytes.resize(bytes.size() + count);
        return offset;
    }

    explicit StudioFixture(int bones = 4, bool ownTextures = true, const char* textureName = "skin.bmp",
        int controllers = 1, int hitboxes = 4) {
        Add(sizeof(studiohdr_t));
        bone = Add(bones * sizeof(mstudiobone_t));
        controller = Add(controllers * sizeof(mstudiobonecontroller_t));
        hitbox = Add(hitboxes * sizeof(mstudiobbox_t));
        sequence = Add(kSequences * sizeof(mstudioseqdesc_t));
        group = Add(kGroups * sizeof(mstudioseqgroup_t));
        animation = Add(kBlends * bones * sizeof(mstudioanim_t) + kAnimationValueBytes);
        attachment = Add(sizeof(mstudioattachment_t));
        event = Add(sizeof(mstudioevent_t));
        transition = Add(1);
        part = Add(sizeof(mstudiobodyparts_t));
        model = Add(sizeof(mstudiomodel_t));
        mesh = Add(sizeof(mstudiomesh_t));
        triangle = Add((1 + kVertices * 4 + 1) * sizeof(short));
        vertexBone = Add(kVertices);
        vertex = Add(kVertices * sizeof(vec3_t));
        normalBone = Add(kVertices);
        normal = Add(kVertices * sizeof(vec3_t));
        skin = Add(sizeof(short));
        texture = ownTextures ? Add(sizeof(mstudiotexture_t)) : 0;
        const int pixels = ownTextures ? Add(kTextureSize * kTextureSize + kPaletteBytes) : 0;

        studiohdr_t& header = Header();
        header.id = IDSTUDIOHEADER;
        header.version = STUDIO_VERSION;
        std::strcpy(header.name, "fixture.mdl");
        header.length = static_cast<int>(bytes.size());
        header.bbmin[0] = -1.0f;
        header.bbmax[0] = 1.0f;
        header.numbones = bones;
        header.boneindex = bone;
        header.numbonecontrollers = controllers;
        header.bonecontrollerindex = controller;
        header.numhitboxes = hitboxes;
        header.hitboxindex = hitbox;
        header.numseq = kSequences;
        header.seqindex = sequence;
        header.numseqgroups = kGroups;
        header.seqgroupindex = group;
        header.numattachments = 1;
        header.attachmentindex = attachment;
        header.numtransitions = 1;
        header.transitionindex = transition;
        header.numbodyparts = 1;
        header.bodypartindex = part;
        header.numskinref = 1;
        header.numskinfamilies = 1;
        header.skinindex = skin;
        for (int i = 0; i < bones; ++i) {
            mstudiobone_t& entry = At<mstudiobone_t>(bone, i);
            std::snprintf(entry.name, sizeof(entry.name), "bone%d", i);
            entry.parent = i == 0 ? -1 : 0;
            for (int& reference : entry.bonecontroller) {
                reference = -1;
            }
            for (float& scale : entry.scale) {
                scale = 1.0f;
            }
        }
        for (int i = 0; i < controllers; ++i) {
            mstudiobonecontroller_t& entry = At<mstudiobonecontroller_t>(controller, i);
            entry.type = STUDIO_X;
            entry.end = 1.0f;
        }
        for (int i = 0; i < hitboxes; ++i) {
            for (float& bound : At<mstudiobbox_t>(hitbox, i).bbmax) {
                bound = 1.0f;
            }
        }
        for (int i = 0; i < kSequences; ++i) {
            mstudioseqdesc_t& entry = At<mstudioseqdesc_t>(sequence, i);
            std::snprintf(entry.label, sizeof(entry.label), "sequence%d", i);
            entry.fps = 30.0f;
            entry.numframes = 2;
            entry.numblends = 1;
            entry.animindex = animation;
            entry.numevents = 1;
            entry.eventindex = event;
        }
        std::strcpy(At<mstudioseqgroup_t>(group, 1).name, "fixture01.mdl");
        // One span with two values on one channel of the first bone.
        const int values = kBlends * bones * static_cast<int>(sizeof(mstudioanim_t));
        At<mstudioanim_t>(animation).offset[0] = static_cast<unsigned short>(values);
        bytes[animation + values] = 2;
        bytes[animation + values + 1] = 2;

        mstudiobodyparts_t& body = At<mstudiobodyparts_t>(part);
        body.base = 1;
        body.nummodels = 1;
        body.modelindex = model;
        mstudiomodel_t& subModel = At<mstudiomodel_t>(model);
        subModel.nummesh = 1;
        subModel.meshindex = mesh;
        subModel.numverts = kVertices;
        subModel.vertinfoindex = vertexBone;
        subModel.vertindex = vertex;
        subModel.numnorms = kVertices;
        subModel.norminfoindex = normalBone;
        subModel.normindex = normal;
        mstudiomesh_t& triangles = At<mstudiomesh_t>(mesh);
        triangles.numtris = 1;
        triangles.triindex = triangle;
        triangles.numnorms = kVertices;
        At<short>(triangle) = kVertices;
        for (int i = 0; i < kVertices; ++i) {
            At<short>(triangle, 1 + i * 4) = static_cast<short>(i);
            At<short>(triangle, 2 + i * 4) = static_cast<short>(i);
            At<float>(normal, i * 3) = 1.0f;
        }
        if (ownTextures) {
            header.numtextures = 1;
            header.textureindex = texture;
            header.texturedataindex = pixels;
            mstudiotexture_t& entry = At<mstudiotexture_t>(texture);
            std::strcpy(entry.name, textureName);
            entry.width = kTextureSize;
            entry.height = kTextureSize;
            entry.index = pixels;
        }
    }

    // A file with nothing but textures, as compilers write next to a model without textures.
    static StudioFixture Companion(const char* textureName = "skin.bmp") {
        StudioFixture companion(0, true, textureName, 0, 0);
        studiohdr_t& header = companion.Header();
        header.numseq = 0;
        header.seqindex = 0;
        header.numseqgroups = 0;
        header.seqgroupindex = 0;
        header.numattachments = 0;
        header.numtransitions = 0;
        header.numbodyparts = 0;
        return companion;
    }
};

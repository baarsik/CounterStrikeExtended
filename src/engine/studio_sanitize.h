#pragma once

// Checks the body of a studio model before it is published to the renderers, the client DLL and the game DLL, which all
// follow its offsets, counts and indices without checks of their own.
//
// A field that would lead a reader outside the file or its fixed arrays is neutralised in memory: a count is clamped, a
// name terminated, a bad optional table dropped. Anything a reader can follow safely is left as it is, even when it is
// not what a compiler would write, so odd but working models keep their look. Only models that cannot be made safe are
// rejected. Values that arrive at run time (sequence, body, skin, frame) are not part of the file; the readers clamp
// them.
//
// The includer provides vec3_t, byte and int32 before this header, as for every other user of studio.h.
#include "studio.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cse {
namespace studio {

// Hitbox hulls live in arrays of this size (STUDIO_NUM_HULLS in r_studio.cpp).
constexpr int kMaximumHitboxes = 128;
#if defined(CSE_DEDICATED_ENGINE)
// The game DLL may query any number of attachments.
constexpr int kMaximumAttachments = 0x7FFFFFFF;
#else
// cl_entity_t holds this many attachments; client DLLs end the process when a model has more.
constexpr int kMaximumAttachments = 4;
#endif
constexpr int kNoParent = -1;
constexpr int kNoController = -1;
// Controller indices 0..3 select a networked byte and anything above selects the mouth.
constexpr int kMouthController = 4;
constexpr int kAnimationChannels = 6;
// Up to here a frame number survives the float arithmetic of the frame estimate; far above any real sequence.
constexpr int kMaximumFrames = 1 << 20;
// Only these motion flags make the bone setup write through motionbone.
constexpr int kMotionBoneFlags = STUDIO_X | STUDIO_Y | STUDIO_Z | STUDIO_LX | STUDIO_LY | STUDIO_LZ;
// Blend counts with a dedicated code path; any other count above one reads two blends.
constexpr int kTwoWayBlends = 2;
constexpr int kFourWayBlends = 4;
constexpr int kNineWayBlends = 9;
// The last frame of an animation span also reads the first value of the next span. Every stock sequence group file ends
// with a span, so that read lands this many bytes behind the file. COM_LoadCacheFile provides them.
constexpr int kNextSpanValues = 2;
constexpr std::size_t kNextSpanBytes = kNextSpanValues * sizeof(mstudioanimvalue_t);
// Bounds the time a file with overlapping tables can cost; the largest stock model needs less than a hundredth.
constexpr std::int64_t kMaximumSteps = std::int64_t{1} << 28;

// How many animation blocks (one mstudioanim_t for each bone) the bone setup reads.
inline int AnimationBlocks(int blends) {
    if (blends <= 1) {
        return 1;
    }
    if (blends == kFourWayBlends || blends == kNineWayBlends) {
        return blends;
    }
    return kTwoWayBlends;
}

class ModelSanitizer {
public:
    // data holds the whole writable file. The first retainedBytes of it are kept in memory, in an allocation of
    // allocationBytes. Repairs are written to data; FinishCopy completes the allocation.
    ModelSanitizer(byte* data, int retainedBytes, int allocationBytes) :
        data_(data), length_(retainedBytes), allocationBytes_(allocationBytes) {
        constexpr std::int64_t kTailAlignment = 16;
        descriptorOffset_ = (allocationBytes_ + static_cast<std::int64_t>(kNextSpanBytes) + kTailAlignment - 1) /
            kTailAlignment * kTailAlignment;
        zeroBlockOffset_ = descriptorOffset_ + static_cast<std::int64_t>(sizeof(mstudioseqdesc_t));
    }

    // False when the model must not be used.
    bool Run() {
        repairing_ = true;
        if (!Pass()) {
            return false;
        }
        return repairs_ == 0 || Verify();
    }

    // Whether a sequence plays its animation from this sequence group file. Valid after Run.
    bool UsesGroup(int group) const {
        for (int i = 0; i < header_.numseq; ++i) {
            if (Load<mstudioseqdesc_t>(header_.seqindex, i).seqgroup == group) {
                return true;
            }
        }
        return false;
    }

    mstudioseqgroup_t Group(int group) const {
        return Load<mstudioseqgroup_t>(header_.seqgroupindex, group);
    }

    // Checks the file of a sequence group; data is null when it is missing. Sequences the file cannot serve are
    // pointed at an empty animation in the model itself, so no reader sees a missing or short group file.
    // Returns false when that was necessary.
    bool CheckGroup(int group, const byte* data, int bytes) {
        bool complete = true;
        for (int i = 0; i < header_.numseq; ++i) {
            mstudioseqdesc_t sequence = Load<mstudioseqdesc_t>(header_.seqindex, i);
            if (sequence.seqgroup != group || header_.numbones == 0) {
                continue;
            }
            const std::int64_t blocks = static_cast<std::int64_t>(AnimationBlocks(sequence.numblends)) *
                header_.numbones;
            bool valid = data && InFile(bytes, sequence.animindex, blocks, sizeof(mstudioanim_t));
            for (std::int64_t block = 0; valid && block < blocks; ++block) {
                const std::int64_t base = sequence.animindex + block * static_cast<int>(sizeof(mstudioanim_t));
                mstudioanim_t animation;
                std::memcpy(&animation, data + base, sizeof(animation));
                for (unsigned short offset : animation.offset) {
                    bool usesPadding = false;
                    valid = valid && (offset == 0 ||
                        AnimationValuesValid(data, bytes, base + offset, sequence.numframes, usesPadding));
                }
            }
            if (!valid) {
                complete = false;
                Repair("sequence group file is missing or damaged");
                UseEmptyAnimation(sequence);
                Store(header_.seqindex, i, sequence);
                groupsChanged_ = true;
            }
        }
        return complete;
    }

    // Must be called after the last CheckGroup; false when the model must not be used.
    bool FinishGroups() {
        return !failed_ && (!groupsChanged_ || Verify());
    }

    // The size of the final allocation; larger than the one passed in only for models that need the safe data.
    std::int64_t AllocationBytes() const {
        return needsTail_ ? zeroBlockOffset_ + ZeroBlockBytes() : allocationBytes_;
    }

    void FinishCopy(byte* model) const {
        if (!needsTail_) {
            return;
        }
        std::memset(model + allocationBytes_, 0, static_cast<std::size_t>(AllocationBytes() - allocationBytes_));
        mstudioseqdesc_t sequence{};
        UseEmptyAnimationOffset(sequence);
        std::memcpy(model + descriptorOffset_, &sequence, sizeof(sequence));
    }

    const studiohdr_t& Header() const {
        return header_;
    }

    int Repairs() const {
        return repairs_;
    }

    // The first repair, or the cause of a rejection.
    const char* Reason() const {
        return reason_;
    }

private:
    static bool InFile(std::int64_t bytes, std::int64_t offset, std::int64_t count, std::size_t elementBytes) {
        return offset >= 0 && count >= 0 && offset <= bytes &&
            count <= (bytes - offset) / static_cast<std::int64_t>(elementBytes);
    }

    // The loader checks the size of each texture before this class runs and stores the number of each texture after it.
    // A table in the same place would change the size with a repair, or be changed by the number.
    void Touch(std::int64_t offset, std::int64_t bytes) const {
        const std::int64_t textures = header_.textureindex;
        const std::int64_t end = textures + header_.numtextures * static_cast<std::int64_t>(sizeof(mstudiotexture_t));
        if (textures != 0 && header_.numtextures > 0 && offset < end && offset + bytes > textures) {
            overlapsTextures_ = true;
        }
    }

    // Copies, because nothing in the format guarantees alignment. The caller has checked the range.
    template<class T>
    T Load(std::int64_t offset, std::int64_t index = 0) const {
        const std::int64_t position = offset + index * static_cast<std::int64_t>(sizeof(T));
        Touch(position, sizeof(T));
        T value;
        std::memcpy(&value, data_ + position, sizeof(T));
        return value;
    }

    template<class T>
    void Store(std::int64_t offset, std::int64_t index, const T& value) {
        std::memcpy(data_ + offset + index * static_cast<std::int64_t>(sizeof(T)), &value, sizeof(T));
    }

    bool Reject(const char* reason) {
        failed_ = true;
        reason_ = reason;
        return false;
    }

    // Records a repair the caller is about to make. The verification pass runs without repairs: a file whose tables
    // overlap could otherwise have one repair undo another.
    bool Repair(const char* reason) {
        if (!repairing_) {
            return Reject(reason);
        }
        if (!reason_) {
            reason_ = reason;
        }
        ++repairs_;
        return true;
    }

    bool Spend(std::int64_t steps) {
        steps_ += steps;
        return steps_ <= kMaximumSteps || Reject("too much overlapping data");
    }

    bool Verify() {
        const char* firstRepair = reason_;
        repairing_ = false;
        const bool valid = Pass();
        repairing_ = true;
        if (valid) {
            reason_ = firstRepair;
        }
        return valid;
    }

    bool Pass() {
        steps_ = 0;
        header_ = Load<studiohdr_t>(0);
        overlapsTextures_ = false;
        const bool valid = HeaderName() && Controllers() && Bones() &&
            Hitboxes() && Attachments() && SequenceGroups() && Sequences() && Transitions() && Textures() && Bodies() &&
            (!overlapsTextures_ || Reject("table inside the textures"));
        if (valid && repairing_) {
            std::memcpy(header_.name, data_ + offsetof(studiohdr_t, name), sizeof(header_.name));
            Store(0, 0, header_);
        }
        return valid;
    }

    // The number of elements, at most count, that lie inside the file. No table can overlap the header.
    int Fit(int offset, int count, std::size_t elementBytes) const {
        if (offset < static_cast<int>(sizeof(studiohdr_t)) || offset > length_ || count <= 0) {
            return 0;
        }
        return static_cast<int>(std::min<std::int64_t>(count,
            (length_ - offset) / static_cast<std::int64_t>(elementBytes)));
    }

    // Reduces a count to the elements that exist and that the readers have room for.
    bool Clamp(int& count, int offset, std::size_t elementBytes, int maximum, const char* reason) {
        const int available = (std::min)(Fit(offset, count, elementBytes), maximum);
        if (count == available) {
            return Spend(available);
        }
        if (!Repair(reason)) {
            return false;
        }
        count = available;
        return Spend(available);
    }

    // The name is only printed. A stock knife fills the whole field and ends in the zero byte of the next one.
    bool HeaderName() {
        constexpr std::size_t kFieldBytes = sizeof(studiohdr_t::name) + sizeof(studiohdr_t::length);
        return std::memchr(data_ + offsetof(studiohdr_t, name), '\0', kFieldBytes) ||
            Text(offsetof(studiohdr_t, name), sizeof(studiohdr_t::name));
    }

    // Terminates a fixed-size string in the file.
    bool Text(std::int64_t offset, std::size_t bytes) {
        Touch(offset, static_cast<std::int64_t>(bytes));
        return Terminate(offset, bytes);
    }

    bool Terminate(std::int64_t offset, std::size_t bytes) {
        if (std::memchr(data_ + offset, '\0', bytes)) {
            return true;
        }
        if (!Repair("name is not terminated")) {
            return false;
        }
        data_[offset + static_cast<std::int64_t>(bytes) - 1] = 0;
        return true;
    }

    std::int64_t ZeroBlockBytes() const {
        const std::size_t animations = static_cast<std::size_t>(kNineWayBlends) * header_.numbones *
            sizeof(mstudioanim_t);
        return static_cast<std::int64_t>((std::max)(animations, sizeof(mstudiomodel_t)));
    }

    void UseEmptyAnimationOffset(mstudioseqdesc_t& sequence) const {
        sequence.seqgroup = 0;
        sequence.animindex = static_cast<int>(zeroBlockOffset_);
    }

    void UseEmptyAnimation(mstudioseqdesc_t& sequence) {
        UseEmptyAnimationOffset(sequence);
        needsTail_ = true;
    }

    bool IsZeroBlock(int offset) {
        if (offset != zeroBlockOffset_) {
            return false;
        }
        needsTail_ = true;
        return true;
    }

    static bool IsTransformBone(int bone) {
        // Every reader keeps one transform per possible bone, so an unused one is stale but readable.
        return bone >= 0 && bone < MAXSTUDIOBONES;
    }

    bool Controllers() {
        if (!Clamp(header_.numbonecontrollers, header_.bonecontrollerindex, sizeof(mstudiobonecontroller_t),
            MAXSTUDIOCONTROLLERS, "bone controller table")) {
            return false;
        }
        for (int i = 0; i < header_.numbonecontrollers; ++i) {
            auto controller = Load<mstudiobonecontroller_t>(header_.bonecontrollerindex, i);
            if (controller.index < 0) {
                if (!Repair("bone controller index")) {
                    return false;
                }
                controller.index = kMouthController;
                Store(header_.bonecontrollerindex, i, controller);
            }
        }
        return true;
    }

    bool Bones() {
        if (header_.numbones < 0) {
            if (!Repair("bone count")) {
                return false;
            }
            header_.numbones = 0;
        }
        // Without its bones nothing else in the file has a meaning.
        if (header_.numbones > MAXSTUDIOBONES ||
            Fit(header_.boneindex, header_.numbones, sizeof(mstudiobone_t)) != header_.numbones) {
            return Reject("bone table");
        }
        int parents[MAXSTUDIOBONES];
        for (int i = 0; i < header_.numbones; ++i) {
            const std::int64_t offset = header_.boneindex + i * static_cast<std::int64_t>(sizeof(mstudiobone_t));
            // Client DLLs copy the name with strcpy.
            if (!Text(offset + static_cast<std::int64_t>(offsetof(mstudiobone_t, name)), sizeof(mstudiobone_t::name))) {
                return false;
            }
            auto bone = Load<mstudiobone_t>(header_.boneindex, i);
            bool changed = false;
            if (bone.parent < kNoParent || bone.parent >= header_.numbones) {
                if (!Repair("bone parent")) {
                    return false;
                }
                bone.parent = kNoParent;
                changed = true;
            }
            for (int& controller : bone.bonecontroller) {
                if (controller != kNoController && (controller < 0 || controller >= header_.numbonecontrollers)) {
                    if (!Repair("bone controller reference")) {
                        return false;
                    }
                    controller = kNoController;
                    changed = true;
                }
            }
            if (changed) {
                Store(header_.boneindex, i, bone);
            }
            parents[i] = bone.parent;
        }
        // The bone setup follows parents until it finds none, so the chains must end.
        for (int i = 0; i < header_.numbones; ++i) {
            int steps = 0;
            for (int parent = parents[i]; parent != kNoParent && steps <= header_.numbones; parent = parents[parent]) {
                ++steps;
            }
            if (steps <= header_.numbones) {
                continue;
            }
            if (!Repair("cyclic bone parents")) {
                return false;
            }
            auto bone = Load<mstudiobone_t>(header_.boneindex, i);
            bone.parent = kNoParent;
            parents[i] = kNoParent;
            Store(header_.boneindex, i, bone);
        }
        return true;
    }

    bool Hitboxes() {
        if (!Clamp(header_.numhitboxes, header_.hitboxindex, sizeof(mstudiobbox_t), kMaximumHitboxes,
            "hitbox table")) {
            return false;
        }
        for (int i = 0; i < header_.numhitboxes; ++i) {
            auto box = Load<mstudiobbox_t>(header_.hitboxindex, i);
            if (IsTransformBone(box.bone)) {
                continue;
            }
            if (!Repair("hitbox bone")) {
                return false;
            }
            // Keep the numbering of the other boxes, and give this one no volume.
            box = {};
            Store(header_.hitboxindex, i, box);
        }
        return true;
    }

    bool Attachments() {
        if (!Clamp(header_.numattachments, header_.attachmentindex, sizeof(mstudioattachment_t), kMaximumAttachments,
            "attachment table")) {
            return false;
        }
        for (int i = 0; i < header_.numattachments; ++i) {
            auto attachment = Load<mstudioattachment_t>(header_.attachmentindex, i);
            if (IsTransformBone(attachment.bone)) {
                continue;
            }
            if (!Repair("attachment bone")) {
                return false;
            }
            attachment.bone = 0;
            Store(header_.attachmentindex, i, attachment);
        }
        return true;
    }

    bool SequenceGroups() {
        // Group 0 is this file. A count above the cache slots only matters when a sequence refers to one of them.
        if (!Clamp(header_.numseqgroups, header_.seqgroupindex, sizeof(mstudioseqgroup_t), kMaximumFrames,
            "sequence group table")) {
            return false;
        }
        for (int i = 0; i < (std::min)(header_.numseqgroups, MAXSTUDIOGROUPS); ++i) {
            const std::int64_t offset = header_.seqgroupindex +
                i * static_cast<std::int64_t>(sizeof(mstudioseqgroup_t));
            if (!Text(offset + static_cast<std::int64_t>(offsetof(mstudioseqgroup_t, name)),
                sizeof(mstudioseqgroup_t::name))) {
                return false;
            }
        }
        return true;
    }

    bool Sequences() {
        if (!Clamp(header_.numseq, header_.seqindex, sizeof(mstudioseqdesc_t), kMaximumFrames, "sequence table")) {
            return false;
        }
        if (header_.numseq == 0) {
            return FallbackSequence();
        }
        for (int i = 0; i < header_.numseq; ++i) {
            const std::int64_t offset = header_.seqindex + i * static_cast<std::int64_t>(sizeof(mstudioseqdesc_t));
            if (!Text(offset + static_cast<std::int64_t>(offsetof(mstudioseqdesc_t, label)),
                sizeof(mstudioseqdesc_t::label)) || !Sequence(offset)) {
                return false;
            }
        }
        return true;
    }

    // The readers use sequence 0 even when the model has none. Texture companions have a zero offset there, which
    // makes the header itself pass for a sequence.
    bool FallbackSequence() {
        if (header_.seqindex == descriptorOffset_) {
            needsTail_ = true;
            return true;
        }
        if (InFile(length_, header_.seqindex, 1, sizeof(mstudioseqdesc_t))) {
            const char* reason = reason_;
            const bool repairing = repairing_;
            const bool overlapsTextures = overlapsTextures_;
            repairing_ = false;
            // No sequence that is counted refers to a group file, so nothing checks the file this one would play from.
            const bool usable = Sequence(header_.seqindex) &&
                (header_.numbones == 0 || Load<mstudioseqdesc_t>(header_.seqindex).seqgroup == 0);
            repairing_ = repairing;
            if (usable) {
                return true;
            }
            failed_ = false;
            overlapsTextures_ = overlapsTextures;
            reason_ = reason;
        }
        if (!Repair("no usable sequence")) {
            return false;
        }
        header_.seqindex = static_cast<int>(descriptorOffset_);
        needsTail_ = true;
        return true;
    }

    bool Sequence(std::int64_t offset) {
        auto sequence = Load<mstudioseqdesc_t>(offset);
        const int repairsBefore = repairs_;
        if (header_.numbones > 0) {
            // A frame number that is not finite passes the range tests of the readers.
            for (float* speed : {&sequence.fps, &sequence.linearmovement[0], &sequence.linearmovement[1],
                &sequence.linearmovement[2]}) {
                if (!std::isfinite(*speed)) {
                    if (!Repair("sequence speed")) {
                        return false;
                    }
                    *speed = 0.0f;
                }
            }
        }
        if (sequence.numframes < 0 || sequence.numframes > kMaximumFrames) {
            if (!Repair("sequence frame count")) {
                return false;
            }
            sequence.numframes = sequence.numframes < 0 ? 0 : kMaximumFrames;
        }
        if ((sequence.motiontype & kMotionBoneFlags) != 0 && !IsTransformBone(sequence.motionbone)) {
            if (!Repair("sequence motion bone")) {
                return false;
            }
            sequence.motionbone = 0;
        }
        if (sequence.numevents != 0) {
            if (!Clamp(sequence.numevents, sequence.eventindex, sizeof(mstudioevent_t), kMaximumFrames,
                "sequence event table")) {
                return false;
            }
            for (int i = 0; i < sequence.numevents; ++i) {
                const std::int64_t event = sequence.eventindex + i * static_cast<std::int64_t>(sizeof(mstudioevent_t));
                if (!Text(event + static_cast<std::int64_t>(offsetof(mstudioevent_t, options)),
                    sizeof(mstudioevent_t::options))) {
                    return false;
                }
            }
        }
        if (!Animation(sequence)) {
            return false;
        }
        if (repairs_ != repairsBefore) {
            Store(offset, 0, sequence);
        }
        return true;
    }

    bool Animation(mstudioseqdesc_t& sequence) {
        if (sequence.seqgroup != 0) {
            // The animation is in another file; see CheckGroup.
            if (sequence.seqgroup > 0 && sequence.seqgroup < (std::min)(header_.numseqgroups, MAXSTUDIOGROUPS)) {
                return true;
            }
            if (!Repair("sequence group")) {
                return false;
            }
            UseEmptyAnimation(sequence);
            return true;
        }
        const std::int64_t blocks = static_cast<std::int64_t>(AnimationBlocks(sequence.numblends)) * header_.numbones;
        if (blocks == 0 || IsZeroBlock(sequence.animindex)) {
            return true;
        }
        if (Fit(sequence.animindex, static_cast<int>(blocks), sizeof(mstudioanim_t)) != blocks) {
            if (!Repair("sequence animation table")) {
                return false;
            }
            UseEmptyAnimation(sequence);
            return true;
        }
        for (std::int64_t block = 0; block < blocks; ++block) {
            const std::int64_t base = sequence.animindex + block * static_cast<std::int64_t>(sizeof(mstudioanim_t));
            auto animation = Load<mstudioanim_t>(base);
            bool changed = false;
            for (unsigned short& channel : animation.offset) {
                bool usesPadding = false;
                if (channel == 0) {
                    continue;
                }
                if (AnimationValuesValid(data_, length_, base + channel, sequence.numframes, usesPadding)) {
                    needsTail_ = needsTail_ || usesPadding;
                    continue;
                }
                if (failed_ || !Repair("animation values")) {
                    return false;
                }
                // No values: the bone keeps its default on this channel.
                channel = 0;
                changed = true;
            }
            if (changed) {
                Store(base, 0, animation);
            }
        }
        return Spend(blocks * kAnimationChannels);
    }

    // Checks every value R_StudioCalcBoneQuaterion and R_StudioCalcBonePosition can read for frames [0, frameCount).
    // The walk for the last frame passes through every span an earlier frame can stop in.
    bool AnimationValuesValid(const byte* data, std::int64_t bytes, std::int64_t offset, int frameCount,
        bool& usesPadding) {
        constexpr int kSpanHeaderValues = 1;
        constexpr std::int64_t kValueBytes = sizeof(mstudioanimvalue_t);
        // A sequence without frames is still sampled at frame 0.
        int frame = (std::max)(frameCount, 1) - 1;
        while (true) {
            if (!Spend(1) || !InFile(bytes, offset, kSpanHeaderValues, sizeof(mstudioanimvalue_t))) {
                return false;
            }
            if (data == data_) {
                Touch(offset, sizeof(mstudioanimvalue_t));
            }
            mstudioanimvalue_t span;
            std::memcpy(&span, data + offset, sizeof(span));
            const int valid = span.num.valid;
            const int total = span.num.total;
            if (total < valid) {
                // The readers restart at frame 0 here and stay in this span.
                frame = 0;
            }
            const bool lastSpan = total > frame;
            const int lastFrameInSpan = lastSpan ? frame : total - 1;
            const std::int64_t end = offset + (kSpanHeaderValues + valid) * kValueBytes;
            if (end > bytes) {
                return false;
            }
            if (lastFrameInSpan + 1 >= total && end + static_cast<std::int64_t>(kNextSpanBytes) > bytes) {
                usesPadding = true;
            }
            if (lastSpan) {
                return true;
            }
            frame -= total;
            offset = end;
        }
    }

    // FindTransition indexes a numtransitions x numtransitions byte table with nodes that start at 1.
    bool Transitions() {
        const std::int64_t nodes = header_.numtransitions;
        if (nodes != 0 && (nodes < 0 || nodes > length_ || header_.transitionindex < 0 ||
            !InFile(length_, header_.transitionindex, nodes * nodes, 1))) {
            if (!Repair("transition table")) {
                return false;
            }
            header_.numtransitions = 0;
        }
        for (int i = 0; i < header_.numseq; ++i) {
            auto sequence = Load<mstudioseqdesc_t>(header_.seqindex, i);
            const auto isNode = [this](int node) {
                return node >= 1 && node <= header_.numtransitions;
            };
            if (sequence.entrynode == 0 || (isNode(sequence.entrynode) && isNode(sequence.exitnode))) {
                continue;
            }
            if (!Repair("transition node")) {
                return false;
            }
            // Not part of the graph: played without a transition.
            sequence.entrynode = 0;
            sequence.exitnode = 0;
            Store(header_.seqindex, i, sequence);
        }
        return true;
    }

    // The loader has already checked the texture table and the pixels.
    bool Textures() {
        // Without textures of its own the model takes them from a companion file, which the renderer checks.
        texturesUsable_ = true;
        if (header_.textureindex == 0) {
            return true;
        }
        for (int i = 0; i < header_.numtextures; ++i) {
            const std::int64_t offset = header_.textureindex + i * static_cast<std::int64_t>(sizeof(mstudiotexture_t));
            if (!Terminate(offset + static_cast<std::int64_t>(offsetof(mstudiotexture_t, name)),
                sizeof(mstudiotexture_t::name))) {
                return false;
            }
        }
        // Skin 0 is used without a look at the family count.
        const std::int64_t families = (std::max)(header_.numskinfamilies, 1);
        const int available = Fit(header_.skinindex, static_cast<int>(length_), sizeof(std::int16_t));
        if (header_.numskinref < 0 || header_.numskinfamilies < 0 || header_.numskinref * families > available) {
            if (!Repair("skin table")) {
                return false;
            }
            header_.numskinref = (std::max)(0, (std::min)(header_.numskinref, available));
            header_.numskinfamilies = header_.numskinref > 0 ?
                static_cast<int>(std::min<std::int64_t>(families, available / header_.numskinref)) : 0;
        }
        const std::int64_t entries = static_cast<std::int64_t>(header_.numskinref) *
            (std::max)(header_.numskinfamilies, 1);
        texturesUsable_ = header_.numtextures > 0 && entries > 0;
        if (!texturesUsable_) {
            return true;
        }
        for (std::int64_t i = 0; i < entries; ++i) {
            const int texture = Load<std::int16_t>(header_.skinindex, i);
            if (texture >= 0 && texture < header_.numtextures) {
                continue;
            }
            if (!Repair("skin texture")) {
                return false;
            }
            Store<std::int16_t>(header_.skinindex, i, 0);
        }
        return Spend(entries);
    }

    bool Bodies() {
        if (!Clamp(header_.numbodyparts, header_.bodypartindex, sizeof(mstudiobodyparts_t), kMaximumFrames,
            "body part table")) {
            return false;
        }
        for (int i = 0; i < header_.numbodyparts; ++i) {
            auto part = Load<mstudiobodyparts_t>(header_.bodypartindex, i);
            const int repairsBefore = repairs_;
            // Both are divisors of the body number.
            if (part.base <= 0) {
                if (!Repair("body part base")) {
                    return false;
                }
                part.base = 1;
            }
            if (part.nummodels == 1 && IsZeroBlock(part.modelindex)) {
                continue;
            }
            if (part.nummodels <= 0 || Fit(part.modelindex, 1, sizeof(mstudiomodel_t)) == 0) {
                if (!Repair("body part without models")) {
                    return false;
                }
                part.nummodels = 1;
                part.modelindex = static_cast<int>(zeroBlockOffset_);
                needsTail_ = true;
                Store(header_.bodypartindex, i, part);
                continue;
            }
            if (!Clamp(part.nummodels, part.modelindex, sizeof(mstudiomodel_t), kMaximumFrames, "sub-model table")) {
                return false;
            }
            if (repairs_ != repairsBefore) {
                Store(header_.bodypartindex, i, part);
            }
            for (int j = 0; j < part.nummodels; ++j) {
                if (!SubModel(part.modelindex + j * static_cast<std::int64_t>(sizeof(mstudiomodel_t)))) {
                    return false;
                }
            }
        }
        return true;
    }

    bool SubModel(std::int64_t offset) {
        auto model = Load<mstudiomodel_t>(offset);
        const int repairsBefore = repairs_;
        if (model.nummesh != 0 && (!texturesUsable_ || model.numverts < 0 || model.numverts > MAXSTUDIOVERTS)) {
            // The renderer has never drawn a sub-model with more vertices than its arrays hold.
            if (!Repair("sub-model cannot be drawn")) {
                return false;
            }
            model.nummesh = 0;
        }
        const int normalVectors = Fit(model.normindex, MAXSTUDIOVERTS, sizeof(vec3_t));
        if (!Clamp(model.nummesh, model.meshindex, sizeof(mstudiomesh_t), kMaximumFrames, "mesh table") ||
            !Clamp(model.numverts, model.vertindex, sizeof(vec3_t), MAXSTUDIOVERTS, "vertex table") ||
            !Clamp(model.numverts, model.vertinfoindex, 1, MAXSTUDIOVERTS, "vertex bone table") ||
            !Clamp(model.numnorms, model.normindex, sizeof(vec3_t), kMaximumFrames, "normal table") ||
            !Clamp(model.numnorms, model.norminfoindex, 1, kMaximumFrames, "normal bone table") ||
            !BoneBytes(model.vertinfoindex, model.numverts) || !BoneBytes(model.norminfoindex, model.numnorms)) {
            return false;
        }
        if (repairs_ != repairsBefore) {
            Store(offset, 0, model);
        }
        std::int64_t normalsLeft = model.numnorms;
        for (int i = 0; i < model.nummesh; ++i) {
            if (!Mesh(model.meshindex + i * static_cast<std::int64_t>(sizeof(mstudiomesh_t)), normalVectors,
                normalsLeft)) {
                return false;
            }
        }
        return true;
    }

    bool BoneBytes(int offset, int count) {
        Touch(offset, count);
        for (int i = 0; i < count; ++i) {
            if (IsTransformBone(data_[static_cast<std::int64_t>(offset) + i])) {
                continue;
            }
            if (!Repair("vertex or normal bone")) {
                return false;
            }
            data_[static_cast<std::int64_t>(offset) + i] = 0;
        }
        return true;
    }

    bool Mesh(std::int64_t offset, int normalVectors, std::int64_t& normalsLeft) {
        auto mesh = Load<mstudiomesh_t>(offset);
        const int repairsBefore = repairs_;
        const std::int64_t skinEntries = static_cast<std::int64_t>(header_.numskinref) *
            (std::max)(header_.numskinfamilies, 1);
        if (mesh.skinref < 0 || (header_.textureindex != 0 && mesh.skinref >= skinEntries)) {
            if (!Repair("mesh skin")) {
                return false;
            }
            mesh.skinref = 0;
        }
        // Lighting walks the normals of all meshes in a row.
        if (mesh.numnorms > normalsLeft) {
            if (!Repair("mesh normal count")) {
                return false;
            }
            mesh.numnorms = static_cast<int>(normalsLeft);
        }
        normalsLeft -= (std::max)(mesh.numnorms, 0);
        if (!Triangles(mesh.triindex, normalVectors)) {
            if (failed_ || !Repair("triangle commands")) {
                return false;
            }
            // An empty command list is a zero word; the triangle count of this mesh is one.
            mesh.numtris = 0;
            mesh.triindex = static_cast<int>(offset + static_cast<std::int64_t>(offsetof(mstudiomesh_t, numtris)));
        }
        if (repairs_ != repairsBefore) {
            Store(offset, 0, mesh);
        }
        return true;
    }

    // Walks the strips and fans of a mesh. Returns false when there is no list to repair, or on a rejection. Vertex
    // numbers above the vertex count are left alone: every 15-bit number is inside the renderer's arrays.
    bool Triangles(std::int64_t offset, int normalVectors) {
        constexpr std::int64_t kWordBytes = sizeof(std::int16_t);
        constexpr int kWordsPerVertex = 4;
        if (offset < static_cast<std::int64_t>(sizeof(studiohdr_t))) {
            return false;
        }
        std::int64_t strip = -1;
        while (true) {
            int command = 0;
            const bool readable = InFile(length_, offset, 1, sizeof(std::int16_t));
            if (readable) {
                command = Load<std::int16_t>(offset);
                if (command == 0) {
                    return true;
                }
                strip = offset;
            }
            const int count = command < 0 ? -command : command;
            if (!readable || !InFile(length_, offset + kWordBytes, count, kWordsPerVertex * sizeof(std::int16_t))) {
                if (strip < 0 || !Repair("triangle command list has no end")) {
                    return false;
                }
                // End the list before the strip that leaves the file.
                Store<std::int16_t>(strip, 0, 0);
                return true;
            }
            offset += kWordBytes;
            for (int i = 0; i < count; ++i) {
                const int vertex = Load<std::int16_t>(offset, 0);
                const int normal = Load<std::int16_t>(offset, 1);
                if (vertex < 0) {
                    if (!Repair("triangle vertex")) {
                        return false;
                    }
                    Store<std::int16_t>(offset, 0, 0);
                }
                if (normal < 0 || normal >= normalVectors) {
                    if (normalVectors == 0 || !Repair("triangle normal")) {
                        return false;
                    }
                    Store<std::int16_t>(offset, 1, 0);
                }
                offset += kWordsPerVertex * kWordBytes;
            }
            if (!Spend(count)) {
                return false;
            }
        }
    }

    byte* data_;
    std::int64_t length_;
    std::int64_t allocationBytes_;
    // Safe data behind the model for references that cannot be repaired in place: an empty sequence, and zeros that
    // serve as an animation without values or as a sub-model without meshes.
    std::int64_t descriptorOffset_;
    std::int64_t zeroBlockOffset_;
    studiohdr_t header_{};
    const char* reason_ = nullptr;
    std::int64_t steps_ = 0;
    int repairs_ = 0;
    bool repairing_ = true;
    bool failed_ = false;
    bool needsTail_ = false;
    bool groupsChanged_ = false;
    bool texturesUsable_ = true;
    mutable bool overlapsTextures_ = false;
};

} // namespace studio
} // namespace cse

#include "play_set.h"

#include "bot.h"
#include "features.h"
#include "play_record.h"
#include "world.h"

namespace cse::botbrain::demo {

bool PlayExporter::Run(SnapshotReader &reader, PlayWriter &writer, PlayExportStats &stats, std::string &error) {
    stats = PlayExportStats();
    PlayTrack track;
    PlayRow row;
    SeenPlayers seenPlayers(m_interpSeconds);
    SnapshotFrame frame;
    // The reply to the last frame's message. The frame after it may hold a
    // later command only.
    RecordedCommand response;
    while (reader.Next(frame, error)) {
        stats.frames++;
        seenPlayers.Apply(frame);
        const RecordedCommand &command = frame.commands.previous;
        // As bb_play_record_add refuses them.
        if (!command.known || !IsValidSnapshot(frame.snapshot) || !IsValidCommand(command.command)) {
            continue;
        }

        std::uint8_t earlierButtons = 0;
        if (response.known && response.demoTime <= command.demoTime) {
            earlierButtons = ActionButtonsOf(response.command);
        }

        response = frame.commands.response;
        if (!track.Add(m_world, frame.snapshot, command.command, command.demoTime, earlierButtons, row)) {
            continue;
        }

        if (!writer.Write(row)) {
            error = "cannot write the play file";
            return false;
        }

        stats.rows++;
    }

    return error.empty();
}

} // namespace cse::botbrain::demo

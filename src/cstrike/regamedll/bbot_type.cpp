#include "bbot_type.h"

namespace cse::bbot {

namespace {

constexpr const char *ZBotWord = "zbot";
constexpr const char *BbotWord = "bbot";

// ASCII alone, whatever the locale.
constexpr char Lower(char letter) {
    constexpr char CaseDistance = 'a' - 'A';
    return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + CaseDistance) : letter;
}

// Whether text is this word of small letters, in any case.
bool IsWord(const char *text, const char *word) {
    while (*word != '\0' && Lower(*text) == *word) {
        text++;
        word++;
    }

    return *word == '\0' && *text == '\0';
}

// The start of what somebody typed: printable ASCII, for it goes to a console.
std::string Shown(const std::string &text) {
    constexpr std::size_t MaxLength = 48;
    constexpr char FirstPrintable = ' ';
    constexpr char LastPrintable = '~';
    std::string shown = text.substr(0, MaxLength);
    for (char &letter : shown) {
        letter = letter >= FirstPrintable && letter <= LastPrintable ? letter : '?';
    }

    return "\"" + shown + "\"";
}

} // namespace

bool ParseBotType(const char *text, BotType &type) {
    type = BotType::ZBot;
    if (text == nullptr) {
        return false;
    }

    if (IsWord(text, BbotWord)) {
        type = BotType::Bbot;
        return true;
    }

    return IsWord(text, ZBotWord);
}

std::string UnknownTypeText(const char *text) {
    return "bot_type " + Shown(text != nullptr ? text : "") + " is neither zbot nor bbot: ZBot plays";
}

BotType TypeLatch::Current() const {
    return m_current;
}

void TypeLatch::Idle(BotType wanted) {
    m_current = wanted;
}

bool TypeLatch::RoundStart(BotType wanted, bool hasBots) {
    const bool changed = wanted != m_current;
    m_current = wanted;
    return changed && hasBots;
}

Join MayJoin(const JoinInput &input) {
    if (input.type == BotType::ZBot) {
        return Join::Yes;
    }

    if (!input.model) {
        return Join::No;
    }

    if (input.map) {
        return Join::Yes;
    }

    // Learning makes the .nav that is missing. Once it has ended the map stays as
    // it is, so a second learner would come and go for ever.
    const bool mayLearn = !input.nav && !input.learned && input.bots == 0;
    return mayLearn ? Join::ToLearn : Join::No;
}

std::string WhyNoBot(const JoinInput &input, const std::string &model, const std::string &map) {
    const std::string start = "bot_type bbot: no bot joins, for ";
    if (input.type == BotType::ZBot) {
        return "";
    }

    if (!input.model) {
        return start + "bot_brain_model " + Shown(model) + " cannot be read";
    }

    if (input.map || (!input.nav && !input.learned)) {
        return "";
    }

    const std::string file = "maps/" + map;
    if (input.misfit) {
        return start + file + ".nav does not fit the map; delete it to have it learned anew";
    }

    const std::string what = input.nav ? file + ".bsp or its .nav cannot be read" : file + ".nav could not be made";
    return start + what + "; bot_type zbot lets ZBot join";
}

} // namespace cse::bbot

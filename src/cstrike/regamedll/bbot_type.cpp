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

} // namespace cse::bbot

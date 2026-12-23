#include "map/brushes.h"

#include <algorithm>

namespace cse::botbrain {

void NavBrushes::Track(const std::vector<int> &models) {
    m_models = models;
    std::sort(m_models.begin(), m_models.end());
    m_models.erase(std::unique(m_models.begin(), m_models.end()), m_models.end());
    m_entries.assign(m_models.size(), Entry());
    m_goneCount = 0;
    m_version++;
}

std::size_t NavBrushes::IndexOf(int model) const {
    const auto place = std::lower_bound(m_models.begin(), m_models.end(), model);
    return place != m_models.end() && *place == model ? static_cast<std::size_t>(place - m_models.begin())
                                                      : m_models.size();
}

void NavBrushes::Set(int model, const NavBrushState &state) {
    const std::size_t index = IndexOf(model);
    if (index >= m_entries.size()) {
        return;
    }

    Entry &entry = m_entries[index];
    if (entry.state.gone != state.gone || entry.state.breakable != state.breakable) {
        m_version++;
    }

    m_goneCount += (state.gone ? 1 : 0) - (entry.state.gone ? 1 : 0);
    entry.told = true;
    entry.state = state;
}

const NavBrushState *NavBrushes::Find(int model) const {
    const std::size_t index = IndexOf(model);
    return index < m_entries.size() && m_entries[index].told ? &m_entries[index].state : nullptr;
}

} // namespace cse::botbrain

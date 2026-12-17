#pragma once

// Smoked check boxes are painted instead of the classic bitmaps: a rounded box that fills with the accent and
// carries an anti-aliased check mark. Shared by the GameUI and Counter-Strike copies of CheckButton.

#include "SmokedGlass.h"
#include "Button.h"
#include "Image.h"
#include <vector>

class CheckImage : public vgui2::Image {
public:
    explicit CheckImage(vgui2::Button* owner)
        : m_owner(owner) {
        UpdateSize();
    }

    void UpdateSize() {
        const int side = vgui2::smoked::Pixels(cse::ui::CheckBoxSize);
        SetSize(side + vgui2::smoked::Pixels(cse::ui::RadioTextGap), side);
    }

    void Paint() override {
        using namespace vgui2;
        int x = 0;
        int y = 0;
        GetPos(x, y);
        const int side = smoked::Pixels(cse::ui::CheckBoxSize);
        const float radius = static_cast<float>(smoked::Pixels(cse::ui::CheckBoxRadius));
        const bool enabled = m_owner->IsEnabled();
        const bool checked = m_owner->IsSelected();
        if (checked) {
            smoked::Fill(x, y, side, side, radius, smoked::ColorOf(!enabled ? cse::ui::DisabledText
                : (m_owner->IsArmed() ? cse::ui::AccentHover : cse::ui::Accent)));
            PaintMark(x, y, side, smoked::ColorOf(cse::ui::OnAccentText));
        } else {
            smoked::Fill(x, y, side, side, radius, smoked::ColorOf(cse::ui::Field));
            const bool highlighted = m_owner->IsArmed() || m_owner->HasFocus();
            const auto edge = enabled && highlighted ? cse::ui::Accent : cse::ui::CheckBoxEdge;
            smoked::Outline(side, side, radius, smoked::ColorOf(enabled ? edge : cse::ui::Edge), x, y);
        }
    }

private:
    // Coverage of the check stroke, cached per box size: the mark is two segments drawn with round joins.
    static const std::vector<std::uint8_t>& Mark(int side) {
        static std::map<int, std::vector<std::uint8_t>> cache;
        std::vector<std::uint8_t>& mask = cache[side];
        if (!mask.empty() || side <= 0) {
            return mask;
        }
        using vgui2::smoked::CornerSamples;
        mask.assign(static_cast<size_t>(side * side), 0);
        // Mark points as fractions of the box side, and the stroke width as a fraction with a two-pixel floor.
        constexpr float StartX = 0.26f;
        constexpr float StartY = 0.52f;
        constexpr float CornerX = 0.43f;
        constexpr float CornerY = 0.69f;
        constexpr float EndX = 0.75f;
        constexpr float EndY = 0.33f;
        constexpr float StrokeFraction = 0.12f;
        constexpr float MinimumStroke = 2.0f;
        const float half = (std::max)(MinimumStroke, side * StrokeFraction) * 0.5f;
        const auto segmentDistance = [](float px, float py, float ax, float ay, float bx, float by) {
            const float dx = bx - ax;
            const float dy = by - ay;
            const float t = (std::clamp)(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
            const float cx = ax + t * dx - px;
            const float cy = ay + t * dy - py;
            return std::sqrt(cx * cx + cy * cy);
        };
        for (int row = 0; row < side; ++row) {
            for (int column = 0; column < side; ++column) {
                int covered = 0;
                for (int sampleY = 0; sampleY < CornerSamples; ++sampleY) {
                    for (int sampleX = 0; sampleX < CornerSamples; ++sampleX) {
                        constexpr float SampleCenter = 0.5f;
                        const float px = column + (sampleX + SampleCenter) / CornerSamples;
                        const float py = row + (sampleY + SampleCenter) / CornerSamples;
                        const float distance = (std::min)(
                            segmentDistance(px, py, side * StartX, side * StartY, side * CornerX, side * CornerY),
                            segmentDistance(px, py, side * CornerX, side * CornerY, side * EndX, side * EndY));
                        covered += distance <= half ? 1 : 0;
                    }
                }
                mask[static_cast<size_t>(row * side + column)] = static_cast<std::uint8_t>(covered);
            }
        }
        return mask;
    }

    static void PaintMark(int x, int y, int side, Color color) {
        using namespace vgui2;
        const std::vector<std::uint8_t>& mask = Mark(side);
        for (int row = 0; row < side; ++row) {
            for (int column = 0; column < side; ++column) {
                const int coverage = mask[static_cast<size_t>(row * side + column)];
                if (coverage == 0) {
                    continue;
                }
                surface()->DrawSetColor(Color(color.r(), color.g(), color.b(),
                    color.a() * coverage / smoked::FullCoverage));
                surface()->DrawFilledRect(x + column, y + row, x + column + 1, y + row + 1);
            }
        }
    }

    vgui2::Button* m_owner;
};

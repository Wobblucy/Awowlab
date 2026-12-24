#include "UI/Panels/Settings/UIPhaseEditorPanel.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "Core/PhaseSettings.h"
#include "Core/UnifiedSettings.h"
#include "Core/LocalizationManager.h"
#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <unordered_map>
#include <vector>

namespace {

using awlui::TextRole;
namespace T = awlui::theme;

// Parse the add-split input: "m:ss" or a plain seconds count.
// Returns the elapsed milliseconds, or -1 when the text doesn't parse.
int32_t parseTimeInputMs(const char* text) {
    const char* colon = std::strchr(text, ':');
    char* end = nullptr;
    if (colon) {
        long minutes = std::strtol(text, &end, 10);
        if (end != colon || minutes < 0) return -1;
        long seconds = std::strtol(colon + 1, &end, 10);
        if (end == colon + 1 || *end != '\0' || seconds < 0 || seconds >= 60) return -1;
        return static_cast<int32_t>((minutes * 60 + seconds) * 1000);
    }
    long seconds = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || seconds < 0) return -1;
    return static_cast<int32_t>(seconds * 1000);
}

std::string spellNameOf(const PhaseEditorData& data, uint32_t spellId) {
    if (data.spellNames) {
        auto it = data.spellNames->find(spellId);
        if (it != data.spellNames->end() && !it->second.empty()) return it->second;
    }
    return "#" + std::to_string(spellId);
}

// A row of the phases ledger: P1, or a rule and where it landed
struct PhaseLine {
    int rule = -1;                 // index into the encounter's rules; -1 is P1
    std::string label;
    std::optional<int32_t> start;  // pull-relative
    int32_t end = 0;
    bool sameTime = false;
    std::string sameAs;
};

// Columns of the ledgers, from the content's left edge
struct Columns {
    float phase, startsOn, shift, startsRight, lengthRight;
    float name, castsRight, firstRight;
    float right;   // the right column: × and Split here
};

Columns columnsFor(float width, const awlui::PullAxis* axis, float left) {
    const float s = awlui::Scale();
    Columns c{};
    c.phase = 12.0f * s;
    c.startsOn = 96.0f * s;
    c.name = 36.0f * s;
    c.right = width - 12.0f * s;
    // The ledger block ends where the track starts, or at the right column
    const float block = axis ? axis->x0 - left - 16.0f * s : width - 136.0f * s;
    c.lengthRight = block;
    c.startsRight = block - 56.0f * s;
    c.shift = c.startsRight - 64.0f * s - 76.0f * s;
    c.firstRight = block;
    c.castsRight = block - 64.0f * s;
    return c;
}

}  // namespace

UIPhaseEditorPanel::UIPhaseEditorPanel() = default;
UIPhaseEditorPanel::~UIPhaseEditorPanel() = default;

void UIPhaseEditorPanel::render(const PhaseEditorData& data) {
    if (!visible_) return;

    // The overlay's meter fills a borderless fullscreen window, so a fresh
    // editor can open behind it. Pull it to the front and focus it the
    // first frame it shows so it's never lost under the meter.
    const bool focus = justOpened_;
    justOpened_ = false;

    // The body fills whatever it's given, so the window opens at a size
    // that fits a few rules and a list of casts and can be resized
    ImVec2 min;
    ImVec2 max;
    if (awlui::BeginToolWindow(L("phases.title"), &visible_, ImVec2(560.0f * awlui::Scale(), 560.0f * awlui::Scale()),
                               focus, &min, &max, "phases")) {
        renderBody(data, min, max, nullptr);
        lastMeasuredSize_ = awlui::ToolWindowSize();
    }
    awlui::EndToolWindow();
}

void UIPhaseEditorPanel::renderBody(const PhaseEditorData& data, ImVec2 min, ImVec2 max, const awlui::PullAxis* axis) {
    const float s = awlui::Scale();
    const float left = min.x;
    const float width = max.x - min.x;
    auto& settings = PhaseSettings::instance();
    const Columns col = columnsFor(width, axis, left);
    const int32_t pullStart = data.ruleInputs.pullStart_ms;
    const int32_t pullLength = std::max(data.ruleInputs.pullEnd_ms - pullStart, 0);

    // --- Add a split at a time, at the top right --------------------------------
    const float lineH = 28.0f * s;
    {
        const float addW = awlui::ButtonWidth(L("common.add"), awlui::ButtonSize::Sm);
        const float fieldW = 72.0f * s;
        const int32_t typed = timeInput_[0] ? parseTimeInputMs(timeInput_) : -1;
        const bool bad = timeInput_[0] && typed <= 0;
        bool exists = false;
        if (const auto* rules = settings.rulesFor(data.encounterId); rules && typed > 0) {
            exists = std::any_of(rules->begin(), rules->end(), [typed](const auto& r) {
                return r.kind == PhaseSettings::RuleKind::Elapsed && r.elapsedMs == typed;
            });
        }
        float x = max.x - addW;
        awlui::MoveTo(ImVec2(x, min.y + (lineH - 22.0f * s) * 0.5f));
        awlui::BeginDisabled(typed <= 0 || exists);
        bool add = awlui::Button(L("common.add"), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Sm);
        awlui::EndDisabled();
        x -= 8.0f * s + fieldW;
        awlui::MoveTo(ImVec2(x, min.y + (lineH - 26.0f * s) * 0.5f));
        add |= awlui::InlineField("##split_at", timeInput_, sizeof(timeInput_), L("phases.time_hint"), fieldW, true, bad) &&
               typed > 0 && !exists;
        const char* note = bad ? L("phases.time_bad") : exists ? L("phases.time_exists") : L("phases.add_at");
        const float noteW = awlui::TextWidth(TextRole::Caption, note);
        awlui::TextAt(ImVec2(x - 10.0f * s - noteW, min.y + (lineH - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                      TextRole::Caption, note, 0.0f, bad ? T::Danger : T::TextSecondary);
        if (add) {
            PhaseSettings::PhaseRule rule;
            rule.kind = PhaseSettings::RuleKind::Elapsed;
            rule.elapsedMs = typed;
            settings.addRule(data.encounterId, rule);
            saveAndFlagChanged();
            timeInput_[0] = '\0';
        }
    }

    // --- The phases the rules produce on this pull ------------------------------------
    std::vector<PhaseSettings::PhaseRule> rules;
    if (const auto* current = settings.rulesFor(data.encounterId)) rules = *current;
    std::vector<PhaseLine> lines;
    {
        PhaseLine first;
        first.label = "P1";
        first.start = 0;
        lines.push_back(first);
        std::vector<PhaseLine> unfired;
        for (size_t i = 0; i < rules.size(); ++i) {
            PhaseLine line;
            line.rule = static_cast<int>(i);
            if (auto at = phase::resolveRuleTime(rules[i], data.ruleInputs)) {
                line.start = std::max(*at - pullStart, 0);
                lines.push_back(line);
            } else {
                unfired.push_back(line);
            }
        }
        std::stable_sort(lines.begin() + 1, lines.end(), [](const PhaseLine& a, const PhaseLine& b) {
            return *a.start < *b.start;
        });
        for (size_t i = 0; i < lines.size(); ++i) {
            PhaseLine& line = lines[i];
            if (line.rule >= 0) {
                const std::string& own = rules[line.rule].label;
                line.label = own.empty() ? "P" + std::to_string(i + 1) : own;
            }
            line.end = i + 1 < lines.size() ? *lines[i + 1].start : pullLength;
            if (i > 0 && *line.start == *lines[i - 1].start) {
                line.sameTime = true;
                line.sameAs = lines[i - 1].label;
            }
        }
        lines.insert(lines.end(), unfired.begin(), unfired.end());
    }
    std::vector<int32_t> phaseStarts;
    for (size_t i = 1; i < lines.size(); ++i) {
        if (lines[i].start && !lines[i].sameTime) phaseStarts.push_back(*lines[i].start);
    }

    float y = min.y + lineH + 14.0f * s;
    awlui::MoveTo(ImVec2(left, y));
    const int fired = static_cast<int>(phaseStarts.size()) + 1;
    const int notFired = static_cast<int>(std::count_if(lines.begin(), lines.end(),
                                                        [](const PhaseLine& l) { return !l.start; }));
    std::string state = rules.empty() ? std::string(L("phases.state_none"))
                                      : LF("phases.state", fired, static_cast<int>(rules.size()));
    if (notFired > 0) state += LF("phases.state_unfired", notFired);
    awlui::SectionCaption(L("common.phases"), state.c_str(), notFired > 0 ? T::Warn : T::TextMuted, width);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
    const awlui::ColumnLabel labels[] = {
        {L("common.phase"), col.phase, false},
        {L("phases.col_starts_on"), col.startsOn, false},
        {L("phases.col_shift"), col.shift, false},
        {L("phases.col_starts"), col.startsRight, true},
        {L("common.length"), col.lengthRight, true},
        {axis ? L("common.this_pull") : nullptr, axis ? axis->x0 - left : 0.0f, false},
    };
    awlui::ColumnLabels(labels, 6, width, 24.0f * s);

    const float ruleH = 32.0f * s;
    for (size_t i = 0; i < lines.size(); ++i) {
        const PhaseLine& line = lines[i];
        awlui::PushId(static_cast<int>(i));
        awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
        if (line.rule >= 0 && removing_ == line.rule) {
            const PhaseSettings::PhaseRule& rule = rules[line.rule];
            std::string what = rule.kind == PhaseSettings::RuleKind::SpellCast ? spellNameOf(data, rule.spellId)
                             : rule.kind == PhaseSettings::RuleKind::Elapsed
                                 ? awlui::format::formatDuration(rule.elapsedMs)
                                 : rule.emoteText;
            const awlui::ConfirmResult answer =
                awlui::InlineConfirm("##remove", LF("phases.remove_q", what.c_str()).c_str(), L("phases.remove"),
                                     L("common.cancel"), width, ruleH);
            if (answer == awlui::ConfirmResult::Confirmed) {
                settings.removeRule(data.encounterId, rule);
                saveAndFlagChanged();
                removing_ = -1;
                // The indices below no longer match the rules; draw them next frame
                awlui::PopId();
                break;
            } else if (answer == awlui::ConfirmResult::Cancelled) {
                removing_ = -1;
            }
            awlui::PopId();
            continue;
        }
        const awlui::RowState row = awlui::BeginRow("##phase", width, ruleH);
        const float midY = (row.min.y + row.max.y) * 0.5f;
        // Phase: the rule's own name, editable; P1 is just P1
        if (line.rule < 0) {
            awlui::CellText(row, col.phase, col.startsOn - col.phase - 8.0f * s, TextRole::Subheading, "P1",
                            T::TextSecondary);
        } else {
            char name[64];
            std::snprintf(name, sizeof(name), "%s", rules[line.rule].label.c_str());
            // A rule that didn't fire has no position to be named after
            const std::string positional = line.start ? line.label : std::string(awlui::format::kNone);
            awlui::MoveTo(ImVec2(row.min.x + col.phase, midY - 13.0f * s));
            if (awlui::LabelField("##label", name, sizeof(name), positional.c_str(), col.startsOn - col.phase - 12.0f * s,
                                  row.hovered)) {
                settings.rules[data.encounterId][line.rule].label = name;
                saveAndFlagChanged();
            }
        }
        // Starts on
        const float startsOnW = col.shift - col.startsOn - 16.0f * s;
        if (line.rule < 0) {
            awlui::CellText(row, col.startsOn, startsOnW, TextRole::Body, L("phases.pull_start"), T::TextMuted);
        } else {
            const PhaseSettings::PhaseRule& rule = rules[line.rule];
            float x = col.startsOn;
            const char* kind = rule.kind == PhaseSettings::RuleKind::SpellCast ? L("phases.kind_cast")
                             : rule.kind == PhaseSettings::RuleKind::Elapsed   ? L("phases.kind_time")
                                                                               : L("phases.kind_emote");
            awlui::CellText(row, x, startsOnW, TextRole::Caption, kind, T::TextMuted);
            x += awlui::TextWidth(TextRole::Caption, kind) + 8.0f * s;
            if (rule.kind == PhaseSettings::RuleKind::SpellCast) {
                if (data.iconFor) {
                    awlui::CellIcon(row, x, data.iconFor(rule.spellId), 16.0f * s);
                    x += 22.0f * s;
                }
                awlui::CellText(row, x, col.startsOn + startsOnW - x, TextRole::Body, spellNameOf(data, rule.spellId).c_str());
            } else if (rule.kind == PhaseSettings::RuleKind::Elapsed) {
                awlui::CellText(row, x, col.startsOn + startsOnW - x, TextRole::Number,
                                awlui::format::formatDuration(rule.elapsedMs).c_str());
            } else {
                const float textW = col.startsOn + startsOnW - x;
                awlui::CellText(row, x, textW, TextRole::Body, rule.emoteText.c_str(), T::TextSecondary);
                if (row.hovered && awlui::TextWidth(TextRole::Body, rule.emoteText.c_str()) > textW) {
                    awlui::ShowTooltip(rule.emoteText.c_str());
                }
            }
        }
        // Shift, for what a rule matched; a time split is its own position
        if (line.rule >= 0 && rules[line.rule].kind != PhaseSettings::RuleKind::Elapsed) {
            int32_t offset = rules[line.rule].offsetMs;
            awlui::MoveTo(ImVec2(row.min.x + col.shift, midY - 12.0f * s));
            if (awlui::SecondsField("##shift", &offset, -60000, 60000, 76.0f * s)) {
                settings.rules[data.encounterId][line.rule].offsetMs = offset;
                saveAndFlagChanged();
            }
            if (awlui::LastItemHovered()) awlui::ItemTooltip(L("phases.shift_tip"));
        } else {
            awlui::CellText(row, col.shift + 32.0f * s, 0.0f, TextRole::Number, awlui::format::kNone, T::TextMuted);
        }
        // Where it landed
        if (!line.start) {
            const char* text = L("phases.not_this_pull");
            awlui::CellText(row, col.lengthRight - awlui::TextWidth(TextRole::Body, text), 0.0f, TextRole::Body, text,
                            T::Warn);
        } else if (line.sameTime) {
            const std::string text = LF("phases.same_time", line.sameAs.c_str());
            awlui::CellText(row, col.lengthRight - awlui::TextWidth(TextRole::Body, text.c_str()), 0.0f, TextRole::Body,
                            text.c_str(), T::TextMuted);
        } else {
            awlui::CellFigure(row, col.startsRight, awlui::format::formatDuration(*line.start).c_str());
            awlui::CellFigure(row, col.lengthRight, awlui::format::formatDuration(line.end - *line.start).c_str(),
                              T::TextSecondary);
            if (axis) {
                awlui::TrackSpan span;
                span.startMs = *line.start;
                span.endMs = line.end;
                span.colour = T::Surface3;
                span.labelColour = T::TextSecondary;
                span.label = line.label.c_str();
                awlui::TrackSpans(*axis, row.min.y, ruleH, &span, 1, 14.0f * s);
            }
        }
        // Remove, while the row is under the mouse
        if (line.rule >= 0 && row.hovered) {
            awlui::MoveTo(ImVec2(row.min.x + col.right - 24.0f * s, midY - 12.0f * s));
            if (awlui::IconButton("##remove", "\xC3\x97")) removing_ = line.rule;
            awlui::ItemTooltip(L("phases.remove_tip"));
        }
        awlui::EndRow();
        awlui::PopId();
    }

    // --- Every boss ability and emote, every time it happened ----------------------------
    struct Moment {
        bool emote = false;
        uint32_t spellId = 0;
        std::string name;
        std::string source;
        std::vector<int32_t> times;   // pull-relative
        bool sameName = false;
    };
    std::vector<Moment> moments;
    for (const auto& cast : data.casts) {
        Moment m;
        m.spellId = cast.spellId;
        m.name = !cast.spell_name.empty() ? cast.spell_name : spellNameOf(data, cast.spellId);
        if (cast.times.empty()) {
            m.times.push_back(cast.time_ms - pullStart);
        } else {
            for (int32_t t : cast.times) m.times.push_back(t - pullStart);
        }
        moments.push_back(std::move(m));
    }
    std::stable_sort(moments.begin(), moments.end(),
                     [](const Moment& a, const Moment& b) { return a.times.front() < b.times.front(); });
    for (Moment& m : moments) {
        m.sameName = std::count_if(moments.begin(), moments.end(), [&](const Moment& o) { return o.name == m.name; }) > 1;
    }
    const size_t abilityCount = moments.size();
    std::vector<Moment> emotes;
    for (const auto& emote : data.emotes) {
        auto it = std::find_if(emotes.begin(), emotes.end(), [&](const Moment& m) { return m.name == emote.text; });
        if (it == emotes.end()) {
            Moment m;
            m.emote = true;
            m.name = emote.text;
            m.source = emote.source_name;
            emotes.push_back(std::move(m));
            it = emotes.end() - 1;
        }
        it->times.push_back(emote.time_ms - pullStart);
    }
    moments.insert(moments.end(), emotes.begin(), emotes.end());

    awlui::Reserve(ImVec2(width, 16.0f * s));
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
    if (moments.empty()) {
        awlui::TextIn(TextRole::Body, T::TextMuted, L("phases.nothing_to_split"));
        awlui::PopSpacing();
        return;
    }
    awlui::SectionCaption(L("phases.abilities_caption"), axis ? L("phases.abilities_state") : nullptr, T::TextMuted,
                          width);
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
    const float headerTop = awlui::Cursor().y;
    const awlui::ColumnLabel momentLabels[] = {
        {L("common.ability"), col.name, false},
        {L("common.casts"), col.castsRight, true},
        {L("phases.col_first"), col.firstRight, true},
    };
    awlui::ColumnLabels(momentLabels, 3, axis ? axis->x0 - left - 8.0f * s : width, 24.0f * s);
    if (axis) awlui::TimeAxis(*axis, headerTop, 24.0f * s, hoverMs_);

    const float areaTop = awlui::Cursor().y;
    awlui::MoveTo(ImVec2(left, areaTop));
    awlui::BeginArea("##moments", ImVec2(width, max.y - areaTop));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float rowH = 28.0f * s;
    const float listTop = awlui::Cursor().y;
    const float listBottom = listTop + rowH * static_cast<float>(moments.size() + (emotes.empty() ? 0 : 1));
    if (axis) awlui::PhaseBands(*axis, listTop, listBottom, phaseStarts.data(), static_cast<int>(phaseStarts.size()));
    int32_t hover = -1;
    for (size_t i = 0; i < moments.size(); ++i) {
        const Moment& m = moments[i];
        if (i == abilityCount && !emotes.empty()) {
            const awlui::RowState caption = awlui::BeginRow("##emotes", width, rowH);
            awlui::CellText(caption, 12.0f * s, 0.0f, TextRole::Caption, L("phases.emotes"), T::TextSecondary);
            awlui::EndRow();
        }
        awlui::PushId(static_cast<int>(i));
        const awlui::RowState row = awlui::BeginRow("##moment", width, rowH);
        // Which phase this one already starts, if any
        std::string startsPhase;
        for (const PhaseLine& line : lines) {
            if (line.rule < 0) continue;
            const auto& rule = rules[line.rule];
            const bool match = m.emote ? rule.kind == PhaseSettings::RuleKind::Emote && rule.emoteText == m.name
                                       : rule.kind == PhaseSettings::RuleKind::SpellCast && rule.spellId == m.spellId;
            if (match) startsPhase = line.label;
        }
        float x = col.name;
        const float nameRight = col.castsRight - 48.0f * s;
        if (m.emote) {
            awlui::CellText(row, x, 0.0f, TextRole::Body, m.source.c_str(), T::TextSecondary);
            x += awlui::TextWidth(TextRole::Body, m.source.c_str()) + 8.0f * s;
            awlui::CellText(row, x, nameRight - x, TextRole::Body, m.name.c_str());
            if (row.hovered && awlui::TextWidth(TextRole::Body, m.name.c_str()) > nameRight - x) {
                awlui::ShowTooltip(m.name.c_str());
            }
        } else {
            if (data.iconFor) awlui::CellIcon(row, 12.0f * s, data.iconFor(m.spellId), 16.0f * s);
            awlui::CellText(row, x, nameRight - x, TextRole::Body, m.name.c_str());
            if (m.sameName) {
                const float after = x + std::min(awlui::TextWidth(TextRole::Body, m.name.c_str()), nameRight - x) + 6.0f * s;
                awlui::CellText(row, after, nameRight - after, TextRole::NumberSmall,
                                ("#" + std::to_string(m.spellId)).c_str());
            }
        }
        awlui::CellFigure(row, col.castsRight, std::to_string(m.times.size()).c_str(), T::TextSecondary);
        awlui::CellFigure(row, col.firstRight, awlui::format::formatDuration(m.times.front()).c_str());
        bool split = false;
        if (axis) {
            const int tick = awlui::TrackTicks(*axis, row.min.y, rowH, m.times.data(), static_cast<int>(m.times.size()), true);
            if (tick >= 0) {
                const std::string time = awlui::format::formatDuration(m.times[tick]);
                if (awlui::BeginRichTooltipNow()) {
                    if (tick == 0) {
                        awlui::Subheading(LF("phases.tick_first", m.name.c_str(), time.c_str()).c_str());
                        awlui::TextIn(TextRole::Body, T::TextSecondary, LF("phases.tick_first_detail", time.c_str()).c_str());
                    } else {
                        awlui::Subheading(LF("phases.tick_nth", m.name.c_str(), tick + 1, static_cast<int>(m.times.size()),
                                             time.c_str()).c_str());
                        awlui::TextIn(TextRole::Body, T::TextSecondary, L("phases.tick_nth_detail"));
                    }
                    awlui::EndRichTooltip();
                }
                if (tick == 0 && row.clicked && startsPhase.empty()) split = true;
            }
        }
        // Split here, or the phase it already starts
        const float rightEdge = row.min.x + col.right;
        if (!startsPhase.empty()) {
            const std::string text = LF("phases.starts_phase", startsPhase.c_str());
            awlui::CellText(row, col.right - awlui::TextWidth(TextRole::Caption, text.c_str()), 0.0f, TextRole::Caption,
                            text.c_str(), T::TextSecondary);
        } else if (row.hovered) {
            const float w = awlui::ButtonWidth(L("phases.split_here"), awlui::ButtonSize::Sm);
            awlui::MoveTo(ImVec2(rightEdge - w, (row.min.y + row.max.y) * 0.5f - 11.0f * s));
            split |= awlui::Button(L("phases.split_here"), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Sm);
        }
        if (split) {
            PhaseSettings::PhaseRule rule;
            if (m.emote) {
                rule.kind = PhaseSettings::RuleKind::Emote;
                rule.emoteText = m.name;
            } else {
                rule.kind = PhaseSettings::RuleKind::SpellCast;
                rule.spellId = m.spellId;
            }
            settings.addRule(data.encounterId, rule);
            saveAndFlagChanged();
        }
        awlui::EndRow();
        awlui::PopId();
    }
    if (axis) {
        hover = awlui::TrackHoverMs(*axis, listTop, listBottom);
        awlui::TrackCursor(*axis, listTop, listBottom, hover);
    }
    hoverMs_ = hover;
    awlui::PopSpacing();
    awlui::FadeAreaBottom(24.0f * s, T::Surface0);
    awlui::EndArea();
    awlui::PopSpacing();
}

void UIPhaseEditorPanel::saveAndFlagChanged() {
    auto& cache = SettingsCache::instance();
    cache.get().phaseSettingsJson = PhaseSettings::instance().toJson();
    cache.markDirty();
    rulesChanged_ = true;
}

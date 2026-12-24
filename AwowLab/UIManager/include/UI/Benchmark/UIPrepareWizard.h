#pragma once

#include <cstdint>
#include <string>
#include <memory>
#include <unordered_map>

#include "UI/Benchmark/UIClassificationReview.h"
#include "UI/Panels/Settings/UIPhaseEditorPanel.h"

// Wizard that walks through the three settings a reference profile is built
// with: spell rulings, phase rules and mob weights. "Change settings" reopens
// it against the same reference log.
//
// The settings are global, not per reference, so the overlay, the meters and
// every reference agree on the phases and weights for a boss. This wizard
// edits those shared settings.

class UIMobWeightPanel;
class SpellIconLoader;
struct ExtractedData;

namespace benchmark_ui {

struct PrepareWizardContext {
    uint16_t specId = 0;
    std::string specName;
    std::string playerName;
    std::string encounterName;
    uint32_t encounterId = 0;
    // The reference player, whose damage the weights step shows
    std::string actorGuid;

    // The reference log's events, which the weight step reads to list the
    // mobs in this pull. No database exists yet at this point.
    const ExtractedData* events = nullptr;

    std::unordered_map<uint32_t, std::string> spellNames;
    SpellIconLoader* iconLoader = nullptr;

    // Built by the caller and passed to the phase editor, which only offers
    // the trigger types whose lists are populated. Left empty, only fixed-time
    // phases are available.
    PhaseEditorData phaseData;
};

// Fills the context from the reference's events in BenchmarkSession: the
// phase triggers this pull offers and the times saved rules land on. The
// context's lookups point into itself, so fill it where it will stay.
void fillPrepareContext(PrepareWizardContext& context, uint16_t specId, const std::string& playerName,
                        const std::unordered_map<uint32_t, std::string>& spellNames);

// Hands the wizard the spell icons: the spell roles and the boss's casts
// draw them
void setPrepareIcons(PrepareWizardContext& context, SpellIconLoader* iconLoader);

// The four steps of saving a reference as tabs: Spells (with how many wait
// for a role), Phases, Mob weights, and Check, which the reference preview
// shows once the reference is built, over a rule `width` wide. Returns the
// tab clicked, or -1.
int PrepareStepTabs(uint16_t specId, uint32_t encounterId, int active, bool checkReachable, float width);

// What the user chose to do with the wizard.
enum class PrepareResult : uint8_t {
    Running = 0,   // Still open
    Confirmed,     // Cut the reference with these settings
    Cancelled,     // Leave everything as it was
};

class UIPrepareWizard {
public:
    UIPrepareWizard();
    ~UIPrepareWizard();

    // Opens on `step`: 0 Spells, 1 Phases, 2 Mob weights
    void open(int step = 0);
    void close();
    bool isOpen() const { return open_; }

    PrepareResult render(const PrepareWizardContext& context);

private:
    enum class Step : uint8_t {
        Spells = 0,
        Phases,
        Weights,
    };


public:
    // True once after the user asked to edit spell rulings. The review runs
    // its own render loop, so the caller opens it between frames.
    bool consumeReviewRequest() {
        const bool requested = reviewRequested_;
        reviewRequested_ = false;
        return requested;
    }

private:
    bool open_ = false;
    bool justOpened_ = false;
    bool reviewRequested_ = false;
    Step step_ = Step::Spells;

    // Step 1 is the spell roles table itself
    UIClassificationReview review_;

    // The existing editors, drawn inline rather than as floating windows.
    std::unique_ptr<UIPhaseEditorPanel> phasePanel_;
    std::unique_ptr<UIMobWeightPanel> weightPanel_;
};

} // namespace benchmark_ui

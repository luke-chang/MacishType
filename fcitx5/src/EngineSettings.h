#pragma once

#include <memory>
#include <string>
#include <vector>

#include <fcitx-config/configuration.h>
#include <fcitx-config/option.h>
#include <fcitx-config/rawconfig.h>

#include <MacishType/Manifest.h>

namespace MacishType::Fcitx5 {

// Extra description keys configtool reads beyond type/default: a hover
// tooltip, and for pickers the runtime enum entries — the documented
// EnumAnnotation contract for values only known at runtime.
struct FieldAnnotation {
    std::string tooltip;
    std::vector<std::string> enumTokens;
    std::vector<std::string> enumLabels;

    bool skipDescription() const { return false; }
    bool skipSave() const { return false; }
    void dumpDescription(fcitx::RawConfig &config) const;
};

// Shared with the addon-wide config, which needs the same runtime enum
// entries configtool reads here.
using TextOption =
    fcitx::Option<std::string, fcitx::NoConstrain<std::string>,
                  fcitx::DefaultMarshaller<std::string>, FieldAnnotation>;
using PickerOption = TextOption;

// fcitx configuration composed at runtime from a manifest settings
// schema. Only fields whose behavior can match the macOS host materialize
// as options ("render means equivalent"); unsupported fields keep their
// manifest default in the pushed values, and gated system fields are
// omitted entirely, mirroring macOS availability gating.
class EngineSettings : public fcitx::Configuration {
public:
    // `associatedAvailable` reports whether an associated-mode dictionary
    // is bundled for the engine's language; only then is the
    // enableAssociatedMode system field surfaced (macOS availability gating).
    // `layoutDirectionFixed` is true when the manifest declares
    // `candidateWindow.layoutDirection`; only when it does not does the
    // orientation picker materialize (macOS parity).
    EngineSettings(const std::vector<SettingsSection> &sections,
                   bool associatedAvailable, bool layoutDirectionFixed);

    const char *typeName() const override { return "EngineSettings"; }

    // At least one option materialized → the input method entry is
    // configurable.
    bool hasOptions() const { return !options_.empty(); }

    // JSON object for the JS settings push: every non-gated schema field,
    // pickers resolved token→value.
    std::string valuesToJson() const;

    // Current value of the enableAssociatedMode toggle (false when the
    // field is absent or gated); the addon feeds it to the host.
    bool associatedModeEnabled() const;
    // The current value of the toggle `key`, or `fallback` when it did not
    // materialize (absent, or a gated system field).
    bool toggleValue(const std::string &key, bool fallback) const;
    // The token picked for the picker `key`; empty when it did not
    // materialize.
    std::string pickerToken(const std::string &key) const;

    // Whether candidates list vertically while the engine's candidate window
    // configuration leaves the direction open, which is when the
    // orientation picker exists. "system" follows the sole fcitx global that
    // carries a candidate direction — classicui's "Vertical Candidate List"
    // — falling back to horizontal when it is unreadable. Without the
    // picker the global is the answer too, though the manifest's direction
    // normally overrides it. Read fresh each call, so a session that starts
    // after the global changed picks it up.
    bool layoutVertical() const;

private:
    enum class Kind { Toggle, Text, Number, Picker, HiddenDefault, Gated };
    struct BoundField {
        SettingsField schema;
        Kind kind = Kind::HiddenDefault;
        fcitx::OptionBase *option = nullptr;
    };

    void materializeField(const SettingsField &field, const std::string &name);
    void materializeOrientation();

    bool associatedAvailable_ = false;
    std::vector<BoundField> fields_;
    // Host-level orientation control (not a manifest setting, so kept out of
    // fields_ and the JS values push); non-null only when materialized.
    fcitx::OptionBase *orientationOption_ = nullptr;
    // Configuration keeps raw pointers to its options; they are owned
    // here and destroyed with this object (members before base).
    std::vector<std::unique_ptr<fcitx::OptionBase>> options_;
};

} // namespace MacishType::Fcitx5

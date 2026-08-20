#pragma once

#include <iosfwd>
#include <string_view>

class SettingsReader;

// !\brief One block of settings.ini, owned by the subsystem it configures.
//
// Loading and saving used to live in two long procedures inside Settings, which
// meant Settings knew the field names of every subsystem and a new key needed
// three separate edits that nothing checked against each other. A binding keeps
// the read and the write next to each other, in the class that owns the values;
// Settings only walks the registered bindings in order.
class ISettingsBinding
{
public:
    virtual ~ISettingsBinding() = default;

    // !\brief The section this binding owns, as it appears in settings.ini.
    // Reported when a load fails, so the user is told which block kept its
    // defaults.
    [[nodiscard]] virtual std::string_view SettingsSection() const = 0;

    // !\brief Read this subsystem's settings.
    // Throws when a required key is missing or malformed; Settings catches that
    // per binding, so one broken block no longer stops the rest of the file.
    virtual void LoadSettings(SettingsReader& reader) = 0;

    // !\brief Write this subsystem's block, section header and comments included.
    // !\param write_defaults [in] True while creating a settings.ini from
    // scratch, where example content is written instead of live state.
    virtual void SaveSettings(std::ostream& out, bool write_defaults) const = 0;
};

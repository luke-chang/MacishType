#include "I18n.h"

#include <cstdlib>
#include <filesystem>

#include <fcitx-utils/i18n.h>

namespace MacishType::Fcitx5 {

void registerTextDomain() {
    const char *home = std::getenv("HOME");
    if (home != nullptr) {
        std::filesystem::path userLocale =
            std::filesystem::path(home) / ".local/share/locale";
        std::error_code errorCode;
        std::filesystem::directory_iterator language(userLocale, errorCode);
        for (; !errorCode && language != std::filesystem::directory_iterator();
             language.increment(errorCode)) {
            std::error_code fileError;
            if (std::filesystem::is_regular_file(
                    language->path() / "LC_MESSAGES" / "fcitx5-macishtype.mo",
                    fileError)) {
                fcitx::registerDomain(kTextDomain, userLocale.c_str());
                return;
            }
        }
    }
    fcitx::registerDomain(kTextDomain, FCITX_INSTALL_LOCALEDIR);
}

} // namespace MacishType::Fcitx5

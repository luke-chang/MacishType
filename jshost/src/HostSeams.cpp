#include "MacishType/HostSeams.h"


namespace MacishType {

namespace {

HostServices installedServices;

} // namespace

void setHostServices(const HostServices &services) {
    installedServices = services;
}

const HostServices &hostServices() { return installedServices; }

std::string translated(const char *text) {
    if (Translator *translator = installedServices.translator) {
        return translator->translate(text);
    }
    return text;
}

std::filesystem::path associatedDictionaryPath(const std::string &language) {
    ResourceLocator *resources = installedServices.resources;
    if (language.empty() || resources == nullptr) {
        return {};
    }
    return resources->locateDataTable("AssociatedDictionary", language);
}

} // namespace MacishType

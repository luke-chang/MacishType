#include "InputModeStrings.h"

#include <windows.h>

#include <vector>

extern HMODULE g_module; // DllMain.cpp

namespace MacishType::Windows {

namespace {

// An RT_STRING resource is a block of sixteen length-prefixed strings:
// block n holds ids (n - 1) * 16 through n * 16 - 1, and an id the block
// leaves out has length zero.
std::wstring FindInBlock(unsigned int id, LANGID language) {
    HRSRC block = FindResourceExW(g_module, RT_STRING,
                                  MAKEINTRESOURCEW(id / 16 + 1), language);
    if (block == nullptr) {
        return {};
    }
    auto *data = static_cast<const wchar_t *>(
        LockResource(LoadResource(g_module, block)));
    if (data == nullptr) {
        return {};
    }
    size_t count = SizeofResource(g_module, block) / sizeof(wchar_t);
    size_t offset = 0;
    for (unsigned int skip = id % 16; skip > 0 && offset < count; --skip) {
        offset += 1 + data[offset];
    }
    if (offset >= count || data[offset] >= count - offset) {
        return {};
    }
    return std::wstring(data + offset + 1, data[offset]);
}

// zh-TW reaches the zh-Hant block through its parents (zh-Hant, zh). A
// chain runs a few steps; the cap only stops a custom locale whose parents
// loop.
constexpr int c_MaxLocaleDepth = 8;

void AppendWithParents(std::vector<LANGID> &chain, std::wstring current) {
    for (int depth = 0; depth < c_MaxLocaleDepth && !current.empty();
         ++depth) {
        LANGID language = LANGIDFROMLCID(
            LocaleNameToLCID(current.c_str(), LOCALE_ALLOW_NEUTRAL_NAMES));
        // FindResourceExW resolves a neutral primary language by the
        // thread's UI language.
        if (PRIMARYLANGID(language) != LANG_NEUTRAL) {
            chain.push_back(language);
        }
        wchar_t parent[LOCALE_NAME_MAX_LENGTH] = L"";
        GetLocaleInfoEx(current.c_str(), LOCALE_SPARENT, parent,
                        ARRAYSIZE(parent));
        current = parent;
    }
}

std::vector<std::wstring> UserUILanguages() {
    ULONG count = 0;
    ULONG size = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr,
                                     &size) ||
        size == 0) {
        return {};
    }
    std::wstring buffer(size, L'\0');
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, buffer.data(),
                                     &size)) {
        return {};
    }
    std::vector<std::wstring> names;
    for (const wchar_t *name = buffer.c_str(); *name != L'\0';
         name += wcslen(name) + 1) {
        names.emplace_back(name);
    }
    return names;
}

std::vector<LANGID> LanguageChain() {
    std::vector<LANGID> chain;
    for (const std::wstring &name : UserUILanguages()) {
        AppendWithParents(chain, name);
    }
    // The .rc's catch-all block.
    chain.push_back(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US));
    return chain;
}

} // namespace

std::wstring LoadModeString(unsigned int id) {
    // The taskbar is system UI, so its strings follow the user's UI
    // languages rather than any the hosting application set for this
    // thread. Nor may the lookup set one of its own: these calls run on
    // threads the TIP does not own, and a thread pool worker that returns
    // from its callback with a thread UI language set fails fast.
    // Changing the display language takes a sign-out, so one reading holds
    // for the process.
    static const std::vector<LANGID> chain = LanguageChain();
    for (LANGID language : chain) {
        if (std::wstring text = FindInBlock(id, language); !text.empty()) {
            return text;
        }
    }
    return {};
}

} // namespace MacishType::Windows

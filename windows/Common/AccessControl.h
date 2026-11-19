#pragma once

#include <windows.h>

#include <aclapi.h>

#include <array>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace MacishType::Windows {

// What GrantAccess did.
struct GrantResult {
    DWORD error = ERROR_SUCCESS;
    // The call that failed, for the log; null on success.
    const char *failedCall = nullptr;
    // False when the DACL already allowed it all: the entries were there,
    // or the DACL is null.
    bool written = false;
};

namespace Detail {

inline bool SameEntries(const ACL *left, const ACL *right) {
    if (left->AceCount != right->AceCount) {
        return false;
    }
    for (DWORD i = 0; i < left->AceCount; i++) {
        void *leftEntry = nullptr;
        void *rightEntry = nullptr;
        if (!GetAce(const_cast<ACL *>(left), i, &leftEntry) ||
            !GetAce(const_cast<ACL *>(right), i, &rightEntry)) {
            return false;
        }
        WORD size = static_cast<ACE_HEADER *>(leftEntry)->AceSize;
        if (size != static_cast<ACE_HEADER *>(rightEntry)->AceSize ||
            std::memcmp(leftEntry, rightEntry, size) != 0) {
            return false;
        }
    }
    return true;
}

} // namespace Detail

// Adds an entry allowing `rights` to each of `sids` to the DACL of `object`,
// keeping the entries it has. SetEntriesInAclW merges an entry into one the
// SID already has, so granting again changes nothing, and nothing is
// written then. A null DACL already grants everyone everything and is left
// alone: merging into it would lock the object down to the new entries.
inline GrantResult GrantAccess(HANDLE object, SE_OBJECT_TYPE type,
                               DWORD rights,
                               std::initializer_list<WELL_KNOWN_SID_TYPE> sids) {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    DWORD error =
        GetSecurityInfo(object, type, DACL_SECURITY_INFORMATION, nullptr,
                        nullptr, &dacl, nullptr, &descriptor);
    if (error != ERROR_SUCCESS) {
        return {error, "GetSecurityInfo"};
    }
    if (dacl == nullptr) {
        LocalFree(descriptor);
        return {};
    }
    std::vector<std::array<BYTE, SECURITY_MAX_SID_SIZE>> sidBuffers(
        sids.size());
    std::vector<EXPLICIT_ACCESS_W> entries(sids.size());
    size_t i = 0;
    for (WELL_KNOWN_SID_TYPE sid : sids) {
        DWORD size = SECURITY_MAX_SID_SIZE;
        if (!CreateWellKnownSid(sid, nullptr, sidBuffers[i].data(), &size)) {
            error = GetLastError();
            LocalFree(descriptor);
            return {error, "CreateWellKnownSid"};
        }
        EXPLICIT_ACCESS_W &entry = entries[i];
        entry.grfAccessPermissions = rights;
        entry.grfAccessMode = GRANT_ACCESS;
        entry.grfInheritance = NO_INHERITANCE;
        entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        entry.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        entry.Trustee.ptstrName =
            reinterpret_cast<LPWSTR>(sidBuffers[i].data());
        i++;
    }
    PACL merged = nullptr;
    error = SetEntriesInAclW(static_cast<ULONG>(entries.size()),
                             entries.data(), dacl, &merged);
    GrantResult result;
    if (error != ERROR_SUCCESS) {
        result = {error, "SetEntriesInAclW"};
    } else if (!Detail::SameEntries(merged, dacl)) {
        error = SetSecurityInfo(object, type, DACL_SECURITY_INFORMATION,
                                nullptr, nullptr, merged, nullptr);
        result = error == ERROR_SUCCESS ? GrantResult{ERROR_SUCCESS, nullptr,
                                                      true}
                                        : GrantResult{error,
                                                      "SetSecurityInfo"};
    }
    LocalFree(merged);
    LocalFree(descriptor);
    return result;
}

// Whether the token is an AppContainer's, a restricted one, or below medium
// integrity: any of the sandboxes a TIP may be typing in. A token that
// cannot be read counts as sandboxed.
inline bool IsSandboxedToken(HANDLE token) {
    DWORD appContainer = 1;
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenIsAppContainer, &appContainer,
                             sizeof(appContainer), &size) ||
        appContainer != 0 || IsTokenRestricted(token)) {
        return true;
    }
    alignas(TOKEN_MANDATORY_LABEL)
        BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    if (!GetTokenInformation(token, TokenIntegrityLevel, buffer,
                             sizeof(buffer), &size)) {
        return true;
    }
    PSID label = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(buffer)->Label.Sid;
    DWORD integrity =
        *GetSidSubAuthority(label, *GetSidSubAuthorityCount(label) - 1);
    return integrity < SECURITY_MANDATORY_MEDIUM_RID;
}

} // namespace MacishType::Windows

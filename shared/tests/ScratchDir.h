#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

// Scratch directory, unique per concurrently running test binary:
// create_directory reports whether it was this call that created it.
class ScratchDir {
public:
    ScratchDir() {
        auto base = std::filesystem::temp_directory_path();
        for (int attempt = 0; attempt < 1000; ++attempt) {
            auto candidate =
                base / ("macishtype-shared-test-" + std::to_string(attempt));
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error)) {
                path_ = candidate;
                return;
            }
        }
    }

    ~ScratchDir() {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    ScratchDir(const ScratchDir &) = delete;
    ScratchDir &operator=(const ScratchDir &) = delete;

    const std::filesystem::path &path() const { return path_; }

private:
    std::filesystem::path path_;
};

inline void writeFile(const std::filesystem::path &path,
                      std::string_view content) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
}

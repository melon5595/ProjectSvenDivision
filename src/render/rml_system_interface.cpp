#include "render/rml_system_interface.h"
#include "core/cvars.h"
#include "data/usermsg_hook.h"

#include <cstdio>
#include <filesystem>

namespace sdiv {

double RmlSystemInterface::GetElapsedTime() {
    return GetHudState().elapsedTime;
}

bool RmlSystemInterface::LogMessage(Rml::Log::Type type, const Rml::String& message) {
    if (message == lastMessage_) {
        ++repeatCount_;
        if (repeatCount_ > 2) {
            return true;
        }
    } else {
        lastMessage_ = message;
        repeatCount_ = 0;
    }

    if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT || type == Rml::Log::LT_WARNING) {
        Log("[RmlUi] %s\n", message.c_str());
    } else {
        DebugLog("[RmlUi] %s\n", message.c_str());
    }
    return true;
}

RmlFileInterface::RmlFileInterface(std::string rootDir) : rootDir_(std::move(rootDir)) {}

std::string RmlFileInterface::ResolvePath(const Rml::String& path) const {
    std::filesystem::path p(path);
    if (p.is_absolute()) {
        return p.string();
    }
    return (std::filesystem::path(rootDir_) / p).string();
}

Rml::FileHandle RmlFileInterface::Open(const Rml::String& path) {
    std::string full = ResolvePath(path);
    FILE* fp = nullptr;
    if (fopen_s(&fp, full.c_str(), "rb") != 0 || !fp) {
        return 0;
    }
    return reinterpret_cast<Rml::FileHandle>(fp);
}

void RmlFileInterface::Close(Rml::FileHandle file) {
    if (!file) return;
    std::fclose(reinterpret_cast<FILE*>(file));
}

size_t RmlFileInterface::Read(void* buffer, size_t size, Rml::FileHandle file) {
    if (!file) return 0;
    return std::fread(buffer, 1, size, reinterpret_cast<FILE*>(file));
}

bool RmlFileInterface::Seek(Rml::FileHandle file, long offset, int origin) {
    if (!file) return false;
    return std::fseek(reinterpret_cast<FILE*>(file), offset, origin) == 0;
}

size_t RmlFileInterface::Tell(Rml::FileHandle file) {
    if (!file) return 0;
    long pos = std::ftell(reinterpret_cast<FILE*>(file));
    return pos > 0 ? static_cast<size_t>(pos) : 0;
}

} // namespace sdiv

#pragma once

#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/SystemInterface.h>
#include <string>

namespace sdiv {

class RmlSystemInterface final : public Rml::SystemInterface {
public:
    double GetElapsedTime() override;
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;

private:
    std::string lastMessage_;
    int repeatCount_ = 0;
};

class RmlFileInterface final : public Rml::FileInterface {
public:
    explicit RmlFileInterface(std::string rootDir);

    Rml::FileHandle Open(const Rml::String& path) override;
    void Close(Rml::FileHandle file) override;
    size_t Read(void* buffer, size_t size, Rml::FileHandle file) override;
    bool Seek(Rml::FileHandle file, long offset, int origin) override;
    size_t Tell(Rml::FileHandle file) override;

private:
    std::string ResolvePath(const Rml::String& path) const;
    std::string rootDir_;
};

} // namespace sdiv

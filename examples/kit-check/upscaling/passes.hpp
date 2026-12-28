#pragma once
#include "host.hpp"
#include "recorded.hpp"
#include <memory>

namespace upscale_reference {
// Original AMD HLSL, compiled only by the explicitly supplied DXC executable.
// One instance retains one sequence's histories; Device is shared with the host.
class Passes {
public:
    Passes(Device&, const std::filesystem::path& sdkRoot,
           const std::filesystem::path& dxcPath, const std::filesystem::path& sourceRoot,
           const std::filesystem::path& outputDirectory, const std::string& optimization = "-O3");
    ~Passes();
    Passes(const Passes&) = delete;
    Passes& operator=(const Passes&) = delete;
    std::vector<std::uint16_t> run(const RecordedFrame&,
                                 const std::string& frameStem, float preExposure, Deadline);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace upscale_reference

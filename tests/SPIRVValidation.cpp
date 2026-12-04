#include "SPIRVValidation.hpp"

#include <spirv/unified1/spirv.hpp11>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

namespace blackout::tests
{
    bool valid(const std::vector<std::uint32_t>& module, std::string_view name)
    {
#ifdef BLACKOUT_SPIRV_VAL
        const std::filesystem::path path = std::filesystem::temp_directory_path() / std::format("blackout-test-{}.spv", name);
        {
            std::ofstream file(path, std::ios::binary);
            file.write(reinterpret_cast<const char*>(module.data()), static_cast<std::streamsize>(module.size() * 4));
        }
        const std::string command = std::format("\"{}\" --target-env vulkan1.1 \"{}\"", BLACKOUT_SPIRV_VAL, path.string());
        const bool passed = std::system(command.c_str()) == 0;
        if (passed)
        {
            std::filesystem::remove(path);
        }
        return passed;
#else
        static_cast<void>(name);
        return module.size() > 5 && module[0] == spv::MagicNumber;
#endif
    }
}

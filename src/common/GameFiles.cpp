// The game in assets: its files, or a disc image (.iso) with this executable's xbe on it. The xbe must be the one
// this executable was recompiled from; another release's would run its own data under this code. The Europe xbe is
// turned into the US one by europe.patch (tools/europe_patch.py); the rest of the Europe disc is the US files plus
// its languages.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <string_view>

#include "app/GameImage.hpp"
#include "app/app.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/crypto.h"
#include "kernel/disc.h"

extern const char RecompiledImageSHA1[]; // the xbe recompiled into this executable, written by CMake

namespace app
{

    namespace
    {

        namespace fs = std::filesystem;
        blackout::GameImage s_SelectedImage{ {}, {}, RecompiledImageSHA1 };

        // assets beside the exe or in any folder above it (the build output)
        fs::path findAssets()
        {
            auto dir = ExeDir();
            std::error_code ec;
            for (int i = 0; i < 6; i++)
            {
                if (fs::is_directory(dir / "assets", ec))
                    return dir / "assets";
                if (!dir.has_parent_path() || dir.parent_path() == dir)
                    break;
                dir = dir.parent_path();
            }
            return {};
        }

    } // namespace

    const blackout::GameImage& selectedImage()
    {
        return s_SelectedImage;
    }

    std::string Sha1(const std::vector<uint8_t>& data)
    {
        alignas(8) uint8_t ctx[128];
        uint8_t digest[20];
        crypto::ShaInit(ctx);
        crypto::ShaUpdate(ctx, data.data(), data.size());
        crypto::ShaFinal(ctx, digest);
        std::string hex;
        for (uint8_t b : digest)
        {
            hex += "0123456789abcdef"[b >> 4];
            hex += "0123456789abcdef"[b & 15];
        }
        return hex;
    }

    namespace
    {

        bool readHostFile(const fs::path& path, std::vector<uint8_t>& out)
        {
            std::ifstream f(path, std::ios::binary);
            if (!f)
                return false;
            out.assign(std::istreambuf_iterator<char>(f), {});
            return true;
        }

        constexpr char s_EuropeSHA1[] = "796ad8369354e48aa15644d4707dd70bd3bc3b4c";
        constexpr char s_USASHA1[] = "c5bfed25449c8212d7a976f15246e87ead57713f";

        blackout::GameImage describeImage(std::string_view source, std::string_view guest)
        {
            blackout::GameImage image{ {}, {}, RecompiledImageSHA1 };
            std::copy(source.begin(), source.end(), image.SourceSHA1);
            std::copy(guest.begin(), guest.end(), image.GuestSHA1);
            return image;
        }

        class PatchReader
        {
        public:
            PatchReader(const uint8_t* data, size_t size) :
                m_At(data),
                m_End(data + size)
            {
            }

            bool done() const
            {
                return m_At == m_End;
            }

            bool failed() const
            {
                return m_Failed;
            }

            uint8_t byte()
            {
                if (m_At == m_End)
                {
                    m_Failed = true;
                    return 0;
                }
                return *m_At++;
            }

            // 7 bits a byte, low first
            uint64_t number()
            {
                uint64_t n = 0;
                for (int shift = 0; shift < 64; shift += 7)
                {
                    uint8_t b = byte();
                    n |= uint64_t(b & 0x7F) << shift;
                    if (b < 0x80)
                        return n;
                }
                m_Failed = true;
                return 0;
            }

        private:
            const uint8_t* m_At;
            const uint8_t* m_End;
            bool m_Failed = false;
        };

        // europe.patch applied to the Europe xbe, block by block
        struct EuropePatch
        {
            const std::vector<uint8_t>& From;
            PatchReader Patch;
            uint64_t Read = 0;
            std::vector<uint8_t> Out;

            // bytes copied from the Europe xbe with a few of them changed, new bytes, then a move of the read position
            bool applyBlock()
            {
                uint64_t copy = Patch.number();
                if (Read > From.size() || copy > From.size() - Read)
                    return false;
                size_t start = Out.size();
                Out.insert(Out.end(), From.begin() + Read, From.begin() + Read + copy);
                uint64_t changes = Patch.number();
                uint64_t at = 0;
                for (uint64_t i = 0; i < changes && !Patch.failed(); i++)
                {
                    at += Patch.number();
                    if (at >= copy)
                        return false;
                    Out[start + at] += Patch.byte();
                    at++;
                }
                uint64_t added = Patch.number();
                for (uint64_t i = 0; i < added && !Patch.failed(); i++) Out.push_back(Patch.byte());
                return moveRead(Read + copy) && !Patch.failed();
            }

            // even moves forward by half, odd back by half plus one
            bool moveRead(uint64_t from_end)
            {
                uint64_t move = Patch.number();
                uint64_t distance = move >> 1;
                if (distance > From.size())
                    return false;
                if (!(move & 1))
                {
                    Read = from_end + distance;
                    return true;
                }
                if (distance >= from_end)
                    return false;
                Read = from_end - distance - 1;
                return true;
            }
        };

        // europe.patch from the executable's resources
        bool loadEuropePatch(const uint8_t*& data, size_t& size)
        {
            HRSRC res = FindResourceW(nullptr, L"EUROPE", RT_RCDATA);
            if (!res)
                return false;
            data = static_cast<const uint8_t*>(LockResource(LoadResource(nullptr, res)));
            size = SizeofResource(nullptr, res);
            return data && size;
        }

        // the US xbe in place of the Europe one; false leaves it as it was
        bool convertEurope(std::vector<uint8_t>& xbe)
        {
            const uint8_t* data = nullptr;
            size_t size = 0;
            if (!loadEuropePatch(data, size))
                return false;
            EuropePatch europe{ xbe, PatchReader(data, size) };
            while (!europe.Patch.done())
                if (!europe.applyBlock())
                    return false;
            if (Sha1(europe.Out) != s_USASHA1)
                return false;
            xbe = std::move(europe.Out);
            return true;
        }

    } // namespace

    bool FindGame(GameFiles& game)
    {
        fs::path assets = findAssets();
        std::vector<fs::path> isos;
        std::error_code ec;
        if (!assets.empty())
            for (auto& e : fs::directory_iterator(assets, ec))
            {
                std::wstring ext = e.path().extension().wstring();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c)
                {
                    return wchar_t(std::towlower(c));
                });
                if (ext == L".iso" && e.is_regular_file(ec))
                    isos.push_back(e.path());
            }
        std::sort(isos.begin(), isos.end());

        // the first copy with this xbe wins, the extracted files before any image; another release is kept to offer
        GameFiles other;
        blackout::GameImage otherImage{};
        std::unique_ptr<kernel::Disc> other_disc;
        fs::path other_name;
        auto consider = [&](const fs::path& name, std::vector<uint8_t> xbe, std::unique_ptr<kernel::Disc> disc)
        {
            std::string sha = Sha1(xbe);
            const bool europe = sha == s_EuropeSHA1;
            const bool converted = europe && std::string_view(RecompiledImageSHA1) == s_USASHA1 && convertEurope(xbe);
            const char* image_sha = converted ? s_USASHA1 : sha.c_str();
            bool match = std::string_view(image_sha) == RecompiledImageSHA1;
            const char* release = europe ? ", Europe release" : "";
            LOGR("Game: %s in %s, sha1 %s%s, guest sha1 %s%s", IMAGE_XBE, name.string().c_str(), sha.c_str(), release, image_sha, match ? "" : ", another release");
            if (match)
            {
                s_SelectedImage = describeImage(sha, image_sha);
                game = { assets, std::move(xbe) };
                kernel::MountDisc(std::move(disc));
                return true;
            }
            if (other_name.empty())
            {
                otherImage = describeImage(sha, image_sha);
                other = { assets, std::move(xbe) };
                other_disc = std::move(disc);
                other_name = name;
            }
            return false;
        };

        std::vector<uint8_t> xbe;
        bool extracted = !assets.empty() && readHostFile(assets / IMAGE_XBE, xbe);
        if (extracted && consider(assets, std::move(xbe), nullptr))
            return true;
        for (const fs::path& iso : isos)
        {
            auto disc = std::make_unique<kernel::Disc>();
            std::string error;
            if (!disc->Open(iso, error))
            {
                LOGW("game: %s: %s", iso.string().c_str(), error.c_str());
                continue;
            }
            if (!disc->Load(IMAGE_XBE, xbe))
            {
                LOGW("game: %s has no %s", iso.string().c_str(), IMAGE_XBE);
                continue;
            }
            if (consider(iso, std::move(xbe), std::move(disc)))
                return true;
        }

        if (other_name.empty())
        {
            MessageBoxW(nullptr, kGame.missing, kGame.short_title, MB_ICONERROR);
            return false;
        }
        std::wstring text = other_name.filename().wstring() +
                            L" is a different release of the game than this build was made from, and will most likely "
                            L"crash.\n\nStart it anyway?";
        int answer = MessageBoxW(nullptr, text.c_str(), kGame.short_title, MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2);
        if (answer != IDYES)
            return false;
        s_SelectedImage = otherImage;
        game = std::move(other);
        kernel::MountDisc(std::move(other_disc));
        return true;
    }

} // namespace app

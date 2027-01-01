#pragma once
#include "framework.hpp"
#include "cpprt.hpp"
#include "GlassEngine.hpp"
#include "uDwmProjection.hpp"

// Is a window dark? Its text is white then, and the glass behind it has to be dark as well.
//
// Windows keeps the answer (DWMWA_USE_IMMERSIVE_DARK_MODE) as one bit in its record of the window. Where that bit
// lives is read from Windows' own setter, CWindowList::SetUseDarkModeColors, and only believed when the code looks
// exactly as expected, appears once, and points next to a field that is already known. Otherwise every window
// follows the light or dark setting of the account.
namespace OpenGlass::LiquidWindowColour
{
	inline constexpr int c_notFound = -1;
	inline bool g_appsAreDark{ false };
	inline bool g_taskbarIsDark{ false };

	inline int FindDarkBit()
	{
		const auto module = reinterpret_cast<const BYTE*>(GetModuleHandleW(L"uDWM.dll"));
		if (!module)
		{
			return c_notFound;
		}
		const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(module + reinterpret_cast<const IMAGE_DOS_HEADER*>(module)->e_lfanew);
		const auto sections = std::span{ IMAGE_FIRST_SECTION(headers), headers->FileHeader.NumberOfSections };
		// mov dl, [rcx+field]; mov al, dl; shr al, 2; and al, 1; cmp al, sil; je; and dl, 0FBh; shl sil, 2; or dl, sil; mov [rcx+field], dl
		constexpr short code[]
		{
			0x8A, 0x91, -1, -1, 0x00, 0x00, 0x8A, 0xC2, 0xC0, 0xE8, 0x02, 0x24, 0x01, 0x40, 0x3A, 0xC6, 0x74, -1,
			0x80, 0xE2, 0xFB, 0x40, 0xC0, 0xE6, 0x02, 0x40, 0x0A, 0xD6, 0x88, 0x91, -1, -1, 0x00, 0x00
		};
		auto found = c_notFound;
		for (const auto& section : sections)
		{
			if (!(section.Characteristics & IMAGE_SCN_MEM_EXECUTE) || !(section.Characteristics & IMAGE_SCN_MEM_READ))
			{
				continue;
			}
			const std::span bytes{ module + section.VirtualAddress, std::min(section.Misc.VirtualSize, section.SizeOfRawData) };
			for (size_t i = 0; i + std::size(code) <= bytes.size(); ++i)
			{
				if (bytes[i] != 0x8A || bytes[i + 1] != 0x91)
				{
					continue;
				}
				if (!std::equal(std::begin(code), std::end(code), bytes.begin() + i, [](short expected, BYTE actual) { return expected < 0 || expected == actual; }))
				{
					continue;
				}
				const int field = bytes[i + 2] | (bytes[i + 3] << 8), stored = bytes[i + 30] | (bytes[i + 31] << 8);
				const auto neighbour = static_cast<int>(uDWM::CWindowData_GetClientBlurAttribute.offset());
				if (field != stored || std::abs(field - neighbour) > 32 || found != c_notFound)
				{
					return c_notFound;
				}
				found = field;
			}
		}
		return found;
	}

	inline void Update()
	{
		const auto key = GlassEngine::GetPersonalizeKey();
		const auto read = [key](PCWSTR name)
		{
			DWORD light = 1;
			return key && SUCCEEDED(wil::reg::get_value_dword_nothrow(key, name, &light)) && light == 0;
		};
		g_appsAreDark = read(L"AppsUseLightTheme");
		g_taskbarIsDark = read(L"SystemUsesLightTheme");
	}

	inline bool IsDark(const uDWM::CWindowData* data, bool shell)
	{
		if (shell)
		{
			return g_taskbarIsDark;
		}
		static const auto field = FindDarkBit();
		if (field == c_notFound)
		{
			return g_appsAreDark;
		}
		return (reinterpret_cast<const BYTE*>(data)[field] & 4) != 0;
	}
}

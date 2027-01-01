// The app itself: one small window with a switch and two sliders, drawn with the very glass it controls.
// Nothing of it keeps running once the window is closed.
//
//   LiquidWindows                     opens the window
//   LiquidWindows /switch             turns the glass on or off (Ctrl+Alt+G)
//   LiquidWindows /remove             takes everything away again
//   LiquidWindows /picture <file>     draws the window into a picture, without opening it or changing anything
#include "pch.h"
#include "Shared.hpp"
#include "Canvas.hpp"
#include "Setup.hpp"
#include "resource.h"
#include <thread>

using namespace OpenGlass;
using winrt::com_ptr;
using winrt::check_hresult;

namespace
{
	constexpr float c_width = 440, c_height = 424;
	constexpr UINT WM_DONE = WM_APP + 1;
	constexpr UINT_PTR c_look = 1, c_move = 2;
	constexpr DWORD c_frost = 24, c_opacity = 100;

	enum class Part { None, Switch, Frost, Opacity, Remove, Close, Minimise };

	D2D1_RECT_F Rect(float x, float y, float w, float h) { return { x, y, x + w, y + h }; }
	D2D1_RECT_F Area(Part part)
	{
		switch (part)
		{
		case Part::Switch: return Rect(332, 108, 62, 34);
		case Part::Frost: return Rect(46, 188, 348, 30);
		case Part::Opacity: return Rect(46, 254, 348, 30);
		case Part::Remove: return Rect(330, 354, 68, 28);
		case Part::Close: return Rect(376, 30, 32, 32);
		case Part::Minimise: return Rect(342, 30, 32, 32);
		default: return {};
		}
	}

	struct App
	{
		HWND window{};
		std::unique_ptr<Canvas> canvas;
		com_ptr<IDXGISwapChain1> chain;
		Setup::State state{ Setup::State::Missing };
		std::wstring note;			// what went wrong last time
		bool dark{};
		bool working{};
		bool focus{};				// the keyboard is in use
		float knob{};				// 0: off, 1: on, in between while it slides
		DWORD frost{ c_frost }, opacity{ c_opacity };
		Part pressed{}, chosen{ Part::Switch };
		D2D1_COLOR_F accent{ .0f, .47f, .84f, 1.f };
		D2D1_RECT_F backdrop{};		// where the wallpaper lies, seen from this window

		bool IsOn() const { return state == Setup::State::On; }
		float Share(Part part) const { return part == Part::Frost ? frost / 100.f : opacity / 200.f; }

		void ReadLook()
		{
			DWORD value{}, size = sizeof(value);
			dark = !RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) && !value;
			if (value = Setup::GetSetting(L"AccentColor", 0); value) accent = { (value & 255) / 255.f, (value >> 8 & 255) / 255.f, (value >> 16 & 255) / 255.f, 1.f };
			frost = std::min(Setup::GetSetting(L"LiquidFrost", c_frost), 100ul);
			opacity = std::min(Setup::GetSetting(L"LiquidTint", c_opacity), 200ul);
		}
		static std::wstring WallpaperPath()
		{
			wchar_t path[MAX_PATH]{};
			SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
			if (*path && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return path;
			ExpandEnvironmentStringsW(L"%APPDATA%\\Microsoft\\Windows\\Themes\\TranscodedWallpaper", path, MAX_PATH);
			return path;
		}
		void Prepare(float scale)
		{
			chain = nullptr;
			canvas = std::make_unique<Canvas>(scale, static_cast<UINT>(c_width * scale), static_cast<UINT>(c_height * scale), DXGI_FORMAT_B8G8R8A8_UNORM, WallpaperPath().c_str());
			if (!window) return;
			DXGI_SWAP_CHAIN_DESC1 desc{};
			desc.Width = canvas->w;
			desc.Height = canvas->h;
			desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			desc.BufferCount = 2;
			desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			com_ptr<IDXGIAdapter> adapter;
			check_hresult(canvas->device.as<IDXGIDevice>()->GetAdapter(adapter.put()));
			com_ptr<IDXGIFactory2> factory;
			check_hresult(adapter->GetParent(IID_PPV_ARGS(factory.put())));
			check_hresult(factory->CreateSwapChainForHwnd(canvas->device.get(), window, &desc, nullptr, nullptr, chain.put()));
			factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
		}
		// The window looks like a pane held in front of the wallpaper, so the picture stays put while the window moves.
		void Place()
		{
			RECT own{ 0, 0, static_cast<LONG>(canvas->w), static_cast<LONG>(canvas->h) };
			MONITORINFO monitor{ sizeof(monitor), { -700, -400, 1900, 1100 } };
			if (window)
			{
				GetWindowRect(window, &own);
				GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
			}
			if (!canvas->wallpaper) return;
			const auto size = canvas->wallpaper->GetSize();
			const auto& m = monitor.rcMonitor;
			const auto W = static_cast<float>(m.right - m.left), H = static_cast<float>(m.bottom - m.top);
			const auto k = std::max(W / size.width, H / size.height);
			const auto x = m.left + (W - size.width * k) / 2 - own.left, y = m.top + (H - size.height * k) / 2 - own.top;
			backdrop = { x, y, x + size.width * k, y + size.height * k };
		}

		void Glass(D2D1_RECT_F shape, float radius, float strength, bool isDark)
		{
			const auto s = canvas->s;
			CLiquidParams params;
			params.shape = { shape.left * s, shape.top * s, shape.right * s, shape.bottom * s };
			params.scale = s;
			params.kind = LiquidKind::Panel;
			params.radius = radius;
			params.dark = isDark;
			params.active = true;
			Shared::g_liquidFrost = strength < 0.f ? frost / 100.f : 0.f;
			Shared::g_liquidTint = strength < 0.f ? opacity / 100.f : strength;
			const D2D1_RECT_F all{ 0.f, 0.f, static_cast<float>(canvas->w), static_cast<float>(canvas->h) };
			check_hresult(canvas->liquid.Render(canvas->device.get(), canvas->context.get(), canvas->screen.get(), 0, canvas->rtv.get(), nullptr, all, { &params.shape, 1 }, params));
		}

		void Draw()
		{
			auto& c = *canvas;
			const auto s = c.s;
			const auto px = [s](const D2D1_RECT_F& r) { return D2D1::RectF(r.left * s, r.top * s, r.right * s, r.bottom * s); };
			const auto paint = [&](auto&& body)
			{
				c.d2d->BeginDraw();
				body(c.d2d.get());
				check_hresult(c.d2d->EndDraw());
			};
			const auto ink = dark ? White(.96f) : Black();
			const auto soft = dark ? White(.72f) : Black(.8f);
			const auto text = [&](ID2D1DeviceContext* g, std::wstring_view words, float x, float y, float size, D2D1_COLOR_F colour, int weight = 400) { c.Text(g, words, x * s, y * s, size, colour, weight); };
			const auto rightText = [&](ID2D1DeviceContext* g, std::wstring_view words, float right, float y, float size, D2D1_COLOR_F colour)
			{
				com_ptr<IDWriteTextFormat> format;
				check_hresult(c.write->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size * s, L"en-gb", format.put()));
				com_ptr<IDWriteTextLayout> layout;
				check_hresult(c.write->CreateTextLayout(words.data(), static_cast<UINT32>(words.size()), format.get(), 1000.f, 100.f, layout.put()));
				DWRITE_TEXT_METRICS metrics;
				layout->GetMetrics(&metrics);
				text(g, words, right - metrics.width / s, y, size, colour);
			};

			paint([&](ID2D1DeviceContext* g)
			{
				g->Clear(dark ? D2D1::ColorF(.10f, .16f, .30f) : D2D1::ColorF(.55f, .70f, .90f));
				if (c.wallpaper) g->DrawBitmap(c.wallpaper.get(), backdrop, 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
			});
			Glass(Rect(20, 20, c_width - 40, c_height - 40), 26.f, -1.f, dark);

			const auto trackOf = [&](Part part) { const auto a = Area(part); return Rect(a.left + 2, (a.top + a.bottom) / 2 - 2.5f, a.right - a.left - 4, 5); };
			const auto knobOf = [&](Part part, float half) { const auto t = trackOf(part); const auto x = t.left + 13 + (t.right - t.left - 26) * Share(part); return Rect(x - half * 1.45f, (t.top + t.bottom) / 2 - half, half * 2.9f, half * 2); };
			const auto switchBox = Area(Part::Switch);
			const auto slide = knob * 26.f;
			paint([&](ID2D1DeviceContext* g)
			{
				text(g, L"Liquid Windows", 46, 42, 21, ink, 650);
				const std::wstring line = !note.empty() ? note : working ? L"One moment\u2026"
					: state == Setup::State::On ? L"On"
					: state == Setup::State::Off ? L"Off"
					: state == Setup::State::Busy ? L"One moment\u2026"
					: L"Not installed yet. Turn it on to install it.";
				text(g, line, 46, 72, 12.5f, soft);
				c.Icon(g, L'\uE8BB', 387 * s, 41 * s, 10.f, soft);
				c.Icon(g, L'\uE921', 353 * s, 41 * s, 10.f, soft);

				text(g, L"Liquid glass", 46, 107, 15, ink, 600);
				text(g, L"Window frames and the taskbar", 46, 128, 12.5f, soft);
				auto on = accent;
				const auto off = dark ? White(.20f) : Black(.20f);
				on = { off.r + (on.r - off.r) * knob, off.g + (on.g - off.g) * knob, off.b + (on.b - off.b) * knob, off.a + (1.f - off.a) * knob };
				c.Box(g, px(switchBox), 17.f, on);

				for (const auto& [part, name, words] : { std::tuple{ Part::Frost, L"Frost", std::to_wstring(frost) + L"%" }, { Part::Opacity, L"Opacity", std::to_wstring(opacity / 2) + L"%" } })
				{
					const auto track = trackOf(part);
					const auto k = knobOf(part, 1.f);
					text(g, name, 46, Area(part).top - 20, 15, ink, 600);
					rightText(g, words, 394, Area(part).top - 18, 12.5f, soft);
					c.Box(g, px(track), 2.5f, dark ? White(.22f) : Black(.20f));
					c.Box(g, px({ track.left, track.top, (k.left + k.right) / 2, track.bottom }), 2.5f, accent);
				}

				c.Box(g, px(Rect(46, 302, 348, 1)), 0.f, dark ? White(.14f) : Black(.12f));
				text(g, L"Ctrl + Alt + G", 46, 316, 12.5f, ink, 600);
				text(g, L"turns it on or off", 190, 316, 12.5f, soft);
				text(g, L"Ctrl + Win + Shift + Q", 46, 336, 12.5f, ink, 600);
				text(g, L"stops it at once in an emergency", 190, 336, 12.5f, soft);
				if (state != Setup::State::Missing) rightText(g, L"Remove", 394, 362, 12.5f, soft);
			});

			// Knobs: white at rest, clear drops of glass while held.
			const auto handle = [&](Part part, D2D1_RECT_F rest, D2D1_RECT_F held, float radius)
			{
				if (pressed == part)
				{
					Glass(held, (held.bottom - held.top) / 2, .15f, false);
					return;
				}
				paint([&](ID2D1DeviceContext* g)
				{
					for (const auto& [grow, alpha] : { std::pair{ 2.2f, .05f }, { 1.3f, .07f }, { .5f, .09f } }) c.Box(g, px({ rest.left - grow, rest.top - grow + 1, rest.right + grow, rest.bottom + grow + 1 }), radius + grow, D2D1::ColorF(0.f, 0.f, 0.f, alpha));
					c.Box(g, px(rest), radius, White());
				});
			};
			const auto rest = Rect(switchBox.left + 3 + slide, switchBox.top + 3, 30, 28);
			handle(Part::Switch, rest, { rest.left - 7, rest.top - 7, rest.right + 7, rest.bottom + 7 }, 14.f);
			for (const auto part : { Part::Frost, Part::Opacity }) handle(part, knobOf(part, 9.f), knobOf(part, 15.f), 9.f);

			if (focus)
			{
				auto r = chosen == Part::Remove ? Rect(342, 358, 58, 24) : Area(chosen);
				paint([&](ID2D1DeviceContext* g)
				{
					com_ptr<ID2D1SolidColorBrush> brush;
					check_hresult(g->CreateSolidColorBrush(ink, brush.put()));
					g->DrawRoundedRectangle(D2D1::RoundedRect(px({ r.left - 5, r.top - 5, r.right + 5, r.bottom + 5 }), 12 * s, 12 * s), brush.get(), 1.5f * s);
				});
			}
		}
		void Show()
		try
		{
			if (!canvas) Prepare(GetDpiForWindow(window) / 96.f);
			Place();
			Draw();
			com_ptr<ID3D11Texture2D> back;
			check_hresult(chain->GetBuffer(0, IID_PPV_ARGS(back.put())));
			canvas->context->CopyResource(back.get(), canvas->screen.get());
			check_hresult(chain->Present(1, 0));
		}
		catch (const winrt::hresult_error&)
		{
			// The graphics card was reset; the next drawing starts afresh.
			canvas = nullptr;
			chain = nullptr;
		}

		void Look()
		{
			const auto now = Setup::GetState();
			if (now == state && std::abs(knob - IsOn()) < .01f) return;
			if (now != state) note.clear();
			state = now;
			SetTimer(window, c_move, 10, nullptr);
			Show();
		}
		// The long things happen aside, so the window never freezes.
		void Start(HRESULT(*work)())
		{
			if (working) return;
			working = true;
			note.clear();
			Show();
			std::thread{ [work, window = window] { PostMessageW(window, WM_DONE, static_cast<WPARAM>(static_cast<UINT>(work())), 0); } }.detach();
		}
		void Toggle()
		{
			if (state == Setup::State::Missing) Start([] { return Setup::RunElevated(L"/install"); });
			else if (state == Setup::State::On) Start([] { return Setup::Switch(false); });
			else if (state == Setup::State::Off) Start([] { return Setup::Switch(true); });
		}
		void Slide(Part part, float share)
		{
			share = std::clamp(share, 0.f, 1.f);
			auto& value = part == Part::Frost ? frost : opacity;
			const auto next = static_cast<DWORD>(std::lround(share * (part == Part::Frost ? 100.f : 200.f)));
			if (next == value) return;
			value = next;
			Setup::SetSetting(part == Part::Frost ? L"LiquidFrost" : L"LiquidTint", value);
			Show();
		}
		Part Find(LPARAM where) const
		{
			const auto k = GetDpiForWindow(window) / 96.f;
			const auto x = GET_X_LPARAM(where) / k, y = GET_Y_LPARAM(where) / k;
			for (const auto part : { Part::Switch, Part::Frost, Part::Opacity, Part::Remove, Part::Close, Part::Minimise })
			{
				if (part == Part::Remove && state == Setup::State::Missing) continue;
				if (const auto r = Area(part); x >= r.left && x < r.right && y >= r.top && y < r.bottom) return part;
			}
			return Part::None;
		}
		void Press(Part part)
		{
			switch (part)
			{
			case Part::Switch: return Toggle();
			case Part::Remove: return Start([] { Setup::ForgetSettings(); return Setup::RunElevated(L"/remove-files"); });
			case Part::Close: PostMessageW(window, WM_CLOSE, 0, 0); return;
			case Part::Minimise: ShowWindow(window, SW_MINIMIZE); return;
			default: return;
			}
		}

		LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam)
		{
			const auto k = GetDpiForWindow(window) / 96.f;
			switch (message)
			{
			case WM_NCCALCSIZE:
				if (wParam) return 0;	// no title bar of its own
				break;
			case WM_ERASEBKGND:
				return 1;
			case WM_PAINT:
				ValidateRect(window, nullptr);
				Show();
				return 0;
			case WM_WINDOWPOSCHANGED:
				if (!(reinterpret_cast<WINDOWPOS*>(lParam)->flags & SWP_NOMOVE) && canvas) Show();
				return 0;
			case WM_DPICHANGED:
				canvas = nullptr;
				SetWindowPos(window, nullptr, reinterpret_cast<RECT*>(lParam)->left, reinterpret_cast<RECT*>(lParam)->top, static_cast<int>(c_width * k), static_cast<int>(c_height * k), SWP_NOZORDER | SWP_NOACTIVATE);
				Show();
				return 0;
			case WM_SETTINGCHANGE:
			case WM_DWMCOLORIZATIONCOLORCHANGED:
				if (pressed != Part::None) break;
				ReadLook();
				if (wParam == SPI_SETDESKWALLPAPER && canvas) canvas->LoadPicture(WallpaperPath().c_str());
				Show();
				break;
			case WM_NCHITTEST:
			{
				POINT p{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
				ScreenToClient(window, &p);
				return Find(MAKELPARAM(p.x, p.y)) == Part::None ? HTCAPTION : HTCLIENT;
			}
			case WM_LBUTTONDOWN:
				focus = false;
				pressed = Find(lParam);
				SetCapture(window);
				[[fallthrough]];
			case WM_MOUSEMOVE:
				if (pressed == Part::Frost || pressed == Part::Opacity)
				{
					const auto r = Area(pressed);
					Slide(pressed, (GET_X_LPARAM(lParam) / k - r.left - 15) / (r.right - r.left - 30));
				}
				if (message == WM_LBUTTONDOWN) Show();
				return 0;
			case WM_LBUTTONUP:
				if (const auto part = std::exchange(pressed, Part::None); part != Part::None)
				{
					ReleaseCapture();
					Show();
					if (Find(lParam) == part) Press(part);
				}
				return 0;
			case WM_CAPTURECHANGED:
				if (std::exchange(pressed, Part::None) != Part::None) Show();
				return 0;
			case WM_KEYDOWN:
			{
				constexpr Part order[]{ Part::Switch, Part::Frost, Part::Opacity, Part::Remove };
				const auto at = std::ranges::find(order, chosen) - order;
				const auto count = state == Setup::State::Missing ? 3 : 4;
				if (wParam == VK_ESCAPE) return PostMessageW(window, WM_CLOSE, 0, 0), 0;
				if (wParam == VK_TAB) chosen = focus ? order[(at + (GetKeyState(VK_SHIFT) < 0 ? count - 1 : 1)) % count] : Part::Switch;
				else if (wParam == VK_SPACE || wParam == VK_RETURN) Press(chosen);
				else if ((wParam == VK_LEFT || wParam == VK_RIGHT) && (chosen == Part::Frost || chosen == Part::Opacity)) Slide(chosen, Share(chosen) + (wParam == VK_LEFT ? -.02f : .02f));
				else break;
				focus = true;
				Show();
				return 0;
			}
			case WM_TIMER:
				if (wParam == c_look && !working) Look();
				if (wParam == c_move)
				{
					const auto goal = IsOn() ? 1.f : 0.f;
					knob += (goal - knob) * .28f;
					if (std::abs(goal - knob) < .01f) knob = goal, KillTimer(window, c_move);
					Show();
				}
				return 0;
			case WM_DONE:
				working = false;
				Look();
				if (FAILED(static_cast<HRESULT>(wParam))) note = Setup::Explain(static_cast<HRESULT>(wParam));
				ReadLook();
				Show();
				return 0;
			case WM_DESTROY:
				PostQuitMessage(0);
				return 0;
			}
			return DefWindowProcW(window, message, wParam, lParam);
		}
	};

	int OpenWindow()
	{
		if (const auto other = FindWindowW(L"LiquidWindowsApp", nullptr))
		{
			ShowWindow(other, SW_RESTORE);
			SetForegroundWindow(other);
			return 0;
		}
		static App app;
		app.ReadLook();
		app.state = Setup::GetState();
		app.knob = app.IsOn() ? 1.f : 0.f;
		WNDCLASSEXW windowClass{ sizeof(windowClass) };
		windowClass.lpfnWndProc = [](HWND window, UINT message, WPARAM wParam, LPARAM lParam) static -> LRESULT
		{
			if (!app.window) app.window = window;
			return app.Handle(message, wParam, lParam);
		};
		windowClass.hInstance = GetModuleHandleW(nullptr);
		windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		windowClass.hIcon = LoadIconW(windowClass.hInstance, MAKEINTRESOURCEW(IDI_APP));
		windowClass.lpszClassName = L"LiquidWindowsApp";
		RegisterClassExW(&windowClass);

		POINT mouse;
		GetCursorPos(&mouse);
		const auto monitor = MonitorFromPoint(mouse, MONITOR_DEFAULTTONEAREST);
		MONITORINFO info{ sizeof(info) };
		GetMonitorInfoW(monitor, &info);
		const auto& work = info.rcWork;
		const auto window = CreateWindowExW(0, windowClass.lpszClassName, L"Liquid Windows", WS_OVERLAPPED | WS_SYSMENU | WS_MINIMIZEBOX | WS_CAPTION, work.left, work.top, 100, 100, nullptr, nullptr, windowClass.hInstance, nullptr);
		if (!window) return 1;
		const auto k = GetDpiForWindow(window) / 96.f;
		const auto w = static_cast<int>(c_width * k), h = static_cast<int>(c_height * k);
		SetWindowPos(window, nullptr, (work.left + work.right - w) / 2, (work.top + work.bottom - h) / 2, w, h, SWP_NOZORDER | SWP_FRAMECHANGED);
		app.Show();
		ShowWindow(window, SW_SHOWNORMAL);
		SetTimer(window, c_look, 1500, nullptr);
		for (MSG message; GetMessageW(&message, nullptr, 0, 0) > 0;) TranslateMessage(&message), DispatchMessageW(&message);
		return 0;
	}

	int DrawPicture(const std::wstring& file, const std::wstring& how)
	try
	{
		App app;
		app.ReadLook();
		const auto has = [&](PCWSTR word) { return how.find(word) != how.npos; };
		app.dark = has(L"dark");
		app.state = has(L"on") ? Setup::State::On : has(L"off") ? Setup::State::Off : Setup::State::Missing;
		app.knob = app.IsOn() ? 1.f : 0.f;
		app.frost = c_frost;
		app.opacity = c_opacity;
		if (has(L"held")) app.pressed = Part::Frost, app.frost = 60;
		if (has(L"keys")) app.focus = true;
		app.Prepare(2.f);
		app.Place();
		app.Draw();
		app.canvas->Save(file);
		return 0;
	}
	catch (const winrt::hresult_error& error)
	{
		return error.code();
	}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
try
{
	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
	const auto argument = __argc > 1 ? std::wstring{ __wargv[1] } : std::wstring{};
	winrt::init_apartment(winrt::apartment_type::single_threaded);
	if (argument == L"/install") return Setup::Install();
	if (argument == L"/remove-files") return Setup::Remove();
	if (argument == L"/remove")
	{
		Setup::ForgetSettings();
		const auto result = Setup::RunElevated(L"/remove-files");
		if (result != HRESULT_FROM_WIN32(ERROR_CANCELLED)) MessageBoxW(nullptr, SUCCEEDED(result) ? L"Liquid Windows has been removed." : Setup::Explain(result).c_str(), L"Liquid Windows", MB_OK | (SUCCEEDED(result) ? MB_ICONINFORMATION : MB_ICONWARNING));
		return result;
	}
	if (argument == L"/switch")
	{
		if (const auto state = Setup::GetState(); state == Setup::State::On || state == Setup::State::Off) return Setup::Switch(state == Setup::State::Off);
	}
	if (argument == L"/picture" && __argc > 2) return DrawPicture(__wargv[2], __argc > 3 ? __wargv[3] : L"");
	if (!argument.empty() && argument != L"/switch") return ERROR_BAD_ARGUMENTS;
	return OpenWindow();
}
catch (...)
{
	const auto result = winrt::to_hresult();
	MessageBoxW(nullptr, Setup::Explain(result).c_str(), L"Liquid Windows", MB_OK | MB_ICONWARNING);
	return result;
}

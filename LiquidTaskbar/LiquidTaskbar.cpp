// Lives inside explorer.exe. The taskbar paints its own background over the glass that the compositor
// draws behind it; this hides that background and asks for the glass. The service that loads it passes a
// handle to itself: the moment the service ends, for whatever reason, the taskbar gets everything back.
#include <windows.h>
#include <commctrl.h>
#include <ocidl.h>
#include <xamlOM.h>
#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace xaml = winrt::Windows::UI::Xaml;
using winrt::com_ptr;

namespace
{
	// {5B0E2A55-8C0B-4B43-9B8A-6C1D0E6E7F21}
	constexpr CLSID c_watcher{ 0x5b0e2a55, 0x8c0b, 0x4b43, { 0x9b, 0x8a, 0x6c, 0x1d, 0x0e, 0x6e, 0x7f, 0x21 } };
	constexpr UINT_PTR c_subclass = 0x4c51;

	struct AccentPolicy { DWORD state, flags, colour, animation; };
	struct CompositionAttribute { DWORD id; void* data; SIZE_T size; };
	constexpr DWORD c_accentPolicy = 19, c_accentNone = 0, c_accentBlurBehind = 3;

	struct Background
	{
		winrt::weak_ref<xaml::UIElement> element;
		winrt::Windows::UI::Core::CoreDispatcher dispatcher;
		double opacity;
		int64_t token;
	};

	HMODULE g_module{};
	std::atomic<bool> g_on{};
	std::atomic<bool> g_watching{};
	std::mutex g_running;		// one host at a time
	std::mutex g_lock;			// guards g_backgrounds
	std::vector<Background> g_backgrounds;

	bool IsTaskbar(HWND window)
	{
		WCHAR name[32]{};
		GetClassNameW(window, name, ARRAYSIZE(name));
		return !wcscmp(name, L"Shell_TrayWnd") || !wcscmp(name, L"Shell_SecondaryTrayWnd");
	}

	void AskForGlass(HWND window, bool on)
	{
		static const auto set = reinterpret_cast<BOOL(WINAPI*)(HWND, CompositionAttribute*)>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
		AccentPolicy policy{ on ? c_accentBlurBehind : c_accentNone };
		CompositionAttribute attribute{ c_accentPolicy, &policy, sizeof(policy) };
		if (set) set(window, &attribute);
	}

	LRESULT CALLBACK TaskbarProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR)
	{
		if (message == WM_NCDESTROY) RemoveWindowSubclass(window, TaskbarProc, c_subclass);
		const auto result = DefSubclassProc(window, message, wParam, lParam);
		// Explorer may choose its own background again at these moments.
		if (g_on && (message == WM_THEMECHANGED || message == WM_SETTINGCHANGE || message == WM_DWMCOMPOSITIONCHANGED || message == WM_DWMCOLORIZATIONCOLORCHANGED || message == WM_DISPLAYCHANGE))
		{
			AskForGlass(window, true);
		}
		return result;
	}

	// All taskbars of the current thread, one per screen.
	void UpdateWindows(bool on)
	{
		EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM on) -> BOOL
		{
			if (IsTaskbar(window))
			{
				if (on) SetWindowSubclass(window, TaskbarProc, c_subclass, 0);
				else RemoveWindowSubclass(window, TaskbarProc, c_subclass);
				AskForGlass(window, on);
			}
			return TRUE;
		}, on);
	}

	// The previews above the taskbar use the same background control, and those must keep theirs.
	bool IsTaskbarBackground(const xaml::FrameworkElement& element)
	{
		const auto name = element.Name();
		auto inside = name == L"ScreenEdgeStroke";
		if (!inside && name != L"BackgroundFill" && name != L"BackgroundStroke") return false;
		auto parent = xaml::Media::VisualTreeHelper::GetParent(element);
		for (int i = 0; parent && i < 8; ++i, parent = xaml::Media::VisualTreeHelper::GetParent(parent))
		{
			const auto type = winrt::get_class_name(parent);
			if (type == L"Taskbar.TaskbarBackground") inside = true;
			if (type == L"Taskbar.TaskbarFrame") return inside;
		}
		return false;
	}

	void Hide(const xaml::UIElement& element)
	{
		if (g_on && element.Opacity() != 0.) element.Opacity(0.);
	}

	void Take(const xaml::FrameworkElement& element)
	{
		if (!IsTaskbarBackground(element)) return;
		{
			const std::scoped_lock lock{ g_lock };
			std::erase_if(g_backgrounds, [](const Background& known) { return !known.element.get(); });
			for (const auto& known : g_backgrounds) if (known.element.get() == element) return;
			const auto token = element.RegisterPropertyChangedCallback(xaml::UIElement::OpacityProperty(), [](const xaml::DependencyObject& sender, const xaml::DependencyProperty&)
			{
				Hide(sender.as<xaml::UIElement>());
			});
			g_backgrounds.push_back({ element, element.Dispatcher(), element.Opacity(), token });
		}
		Hide(element);
		if (g_on) UpdateWindows(true);
	}

	// Switches every known taskbar, each on its own thread.
	void Switch(bool on)
	{
		g_on = on;
		std::vector<Background> backgrounds;
		{
			const std::scoped_lock lock{ g_lock };
			backgrounds = g_backgrounds;
		}
		for (const auto& background : backgrounds)
		{
			try
			{
				background.dispatcher.RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::High, [background]
				{
					if (const auto element = background.element.get()) element.Opacity(g_on ? 0. : background.opacity);
					UpdateWindows(g_on);
				}).get();
			}
			catch (const winrt::hresult_error&) {}	// that taskbar is gone
		}
	}

	struct Watcher : winrt::implements<Watcher, IObjectWithSite, IVisualTreeServiceCallback2, winrt::non_agile>
	{
		com_ptr<IVisualTreeService3> m_service;
		com_ptr<IXamlDiagnostics> m_diagnostics;
		com_ptr<IUnknown> m_site;

		HRESULT STDMETHODCALLTYPE SetSite(IUnknown* site) noexcept override
		{
			m_site.copy_from(site);
			if (!site) return S_OK;
			if (!m_site.try_as(m_service) || !m_site.try_as(m_diagnostics)) return E_NOINTERFACE;
			// Subscribing from this thread would wait for itself.
			AddRef();
			const auto thread = CreateThread(nullptr, 0, [](void* self) -> DWORD
			{
				com_ptr<Watcher> watcher;
				watcher.attach(static_cast<Watcher*>(self));
				return static_cast<DWORD>(watcher->m_service->AdviseVisualTreeChange(watcher.get()));
			}, this, 0, nullptr);
			if (!thread) return Release(), HRESULT_FROM_WIN32(GetLastError());
			CloseHandle(thread);
			return S_OK;
		}
		HRESULT STDMETHODCALLTYPE GetSite(REFIID iid, void** site) noexcept override
		{
			return m_site ? m_site->QueryInterface(iid, site) : E_FAIL;
		}
		HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement element, VisualMutationType mutation) noexcept override
		try
		{
			if (mutation != Add || std::wstring_view{ element.Type, SysStringLen(element.Type) } != L"Windows.UI.Xaml.Shapes.Rectangle") return S_OK;
			winrt::Windows::Foundation::IInspectable object;
			winrt::check_hresult(m_diagnostics->GetIInspectableFromHandle(element.Handle, reinterpret_cast<::IInspectable**>(winrt::put_abi(object))));
			// Its parents may not be in place yet, so look a moment later.
			if (const auto rectangle = object.try_as<xaml::FrameworkElement>())
			{
				rectangle.Dispatcher().RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::High, [rectangle]
				{
					try { Take(rectangle); }
					catch (const winrt::hresult_error&) {}
				});
			}
			return S_OK;
		}
		catch (...)
		{
			return S_OK;
		}
		HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override { return S_OK; }
	};

	struct Factory : winrt::implements<Factory, IClassFactory>
	{
		HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** object) noexcept override
		try
		{
			*object = nullptr;
			if (outer) return CLASS_E_NOAGGREGATION;
			return winrt::make_self<Watcher>()->QueryInterface(iid, object);
		}
		catch (...)
		{
			return winrt::to_hresult();
		}
		HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
	};

	// Explorer windows can run in processes of their own; only the one with the taskbar matters.
	bool OwnsTaskbar()
	{
		for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, L"Shell_TrayWnd", nullptr)) != nullptr;)
		{
			DWORD process{};
			GetWindowThreadProcessId(window, &process);
			if (process == GetCurrentProcessId()) return true;
		}
		return false;
	}

	bool StartWatching()
	{
		const auto library = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		const auto start = library ? reinterpret_cast<HRESULT(WINAPI*)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, CLSID, LPCWSTR)>(GetProcAddress(library, "InitializeXamlDiagnosticsEx")) : nullptr;
		WCHAR path[MAX_PATH]{};
		if (!start || !GetModuleFileNameW(g_module, path, ARRAYSIZE(path))) return false;
		for (int i = 1; i <= 100; ++i)
		{
			const auto name = L"VisualDiagConnection" + std::to_wstring(i);
			if (const auto hr = start(name.c_str(), GetCurrentProcessId(), L"", path, c_watcher, nullptr); hr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) return SUCCEEDED(hr);
		}
		return false;
	}
}

extern "C" __declspec(dllexport) DWORD WINAPI LiquidTaskbarRun(void* host)
{
	const std::scoped_lock one{ g_running };
	winrt::init_apartment(winrt::apartment_type::multi_threaded);
	// At sign-in the taskbar appears a little after Explorer starts.
	bool gone = false;
	for (int i = 0; !g_watching && !gone && i < 120; ++i)
	{
		if (OwnsTaskbar() && StartWatching())
		{
			g_watching = true;
			HMODULE self;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&LiquidTaskbarRun), &self);
		}
		else gone = WaitForSingleObject(host, 500) != WAIT_TIMEOUT;
	}
	if (g_watching && !gone)
	{
		Switch(true);
		WaitForSingleObject(host, INFINITE);
		Switch(false);
	}
	CloseHandle(host);
	winrt::uninit_apartment();
	return 0;
}

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object)
try
{
	*object = nullptr;
	return clsid == c_watcher ? winrt::make<Factory>()->QueryInterface(iid, object) : CLASS_E_CLASSNOTAVAILABLE;
}
catch (...)
{
	return winrt::to_hresult();
}

extern "C" HRESULT WINAPI DllCanUnloadNow() { return S_FALSE; }

BOOL WINAPI DllMain(HMODULE module, DWORD reason, void*)
{
	if (reason == DLL_PROCESS_ATTACH)
	{
		g_module = module;
		DisableThreadLibraryCalls(module);
	}
	return TRUE;
}

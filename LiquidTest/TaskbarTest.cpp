// Tries LiquidTaskbar.dll on a made-up taskbar inside this very process, on a desktop of its own that is
// never shown. The real taskbar and the real Explorer are not touched, and cannot even be seen from here.
#include <windows.h>
#include <shlobj_core.h>
#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include <cstdio>
#include <functional>
#include <string>

namespace xaml = winrt::Windows::UI::Xaml;
using Shape = xaml::Shapes::Rectangle;

struct TaskbarBackground : xaml::Controls::UserControlT<TaskbarBackground>
{
	Shape fill, stroke;
	winrt::hstring GetRuntimeClassName() const override { return L"Taskbar.TaskbarBackground"; }
	TaskbarBackground()
	{
		xaml::Controls::Grid grid;
		fill.Name(L"BackgroundFill");
		stroke.Name(L"BackgroundStroke");
		stroke.Opacity(.7);
		grid.Children().Append(fill);
		grid.Children().Append(stroke);
		Content(grid);
	}
};
struct TaskbarFrame : xaml::Controls::UserControlT<TaskbarFrame>
{
	winrt::com_ptr<TaskbarBackground> background = winrt::make_self<TaskbarBackground>();
	Shape edge, other;
	winrt::hstring GetRuntimeClassName() const override { return L"Taskbar.TaskbarFrame"; }
	TaskbarFrame()
	{
		xaml::Controls::Grid grid;
		edge.Name(L"ScreenEdgeStroke");
		other.Name(L"RunningIndicator");
		grid.Children().Append(*background);
		grid.Children().Append(edge);
		grid.Children().Append(other);
		Content(grid);
	}
};

bool Is(const Shape& shape, double opacity) { return std::abs(shape.Opacity() - opacity) < .001; }	// kept as a float inside

int g_failed;
FILE* g_log;
void Check(bool right, const char* what)
{
	fprintf(g_log, "%s  %s\n", right ? "ok    " : "FAILED", what);
	if (!right) ++g_failed;
}
bool Until(const std::function<bool()>& ready, DWORD limit = 8000)
{
	for (const auto end = GetTickCount64() + limit; GetTickCount64() < end;)
	{
		for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) TranslateMessage(&message), DispatchMessageW(&message);
		if (ready()) return true;
		MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
	}
	return false;
}
struct Bar
{
	HWND window;
	xaml::Hosting::DesktopWindowXamlSource source;
	winrt::com_ptr<TaskbarFrame> frame;
	Bar(PCWSTR windowClass, const xaml::UIElement& content)
	{
		window = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass, nullptr, WS_POPUP | WS_VISIBLE, 0, 0, 800, 48, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		const auto native = source.as<IDesktopWindowXamlSourceNative>();
		winrt::check_hresult(native->AttachToWindow(window));
		HWND island;
		winrt::check_hresult(native->get_WindowHandle(&island));
		SetWindowPos(island, nullptr, 0, 0, 800, 48, SWP_SHOWWINDOW);
		source.Content(content);
	}
};

int Try(const std::wstring& dll)
{
	winrt::init_apartment(winrt::apartment_type::single_threaded);
	for (const auto name : { L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Preview" })
	{
		WNDCLASSW windowClass{ .lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(nullptr), .lpszClassName = name };
		RegisterClassW(&windowClass);
	}
	const auto manager = xaml::Hosting::WindowsXamlManager::InitializeForCurrentThread();
	const auto first = winrt::make_self<TaskbarFrame>();
	const auto preview = winrt::make_self<TaskbarBackground>();
	Bar bar{ L"Shell_TrayWnd", *first };
	Bar above{ L"Preview", *preview };
	Until([] { return false; }, 500);

	const auto library = LoadLibraryW(dll.c_str());
	const auto run = library ? reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(library, "LiquidTaskbarRun")) : nullptr;
	Check(run, "the taskbar part loads");
	if (!run) return 1;
	// An event plays the service here: when it is set, the service has ended.
	const auto host = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	const auto start = [&]
	{
		HANDLE copy;
		DuplicateHandle(GetCurrentProcess(), host, GetCurrentProcess(), &copy, SYNCHRONIZE, FALSE, 0);
		return CreateThread(nullptr, 0, run, copy, 0, nullptr);
	};
	const auto hidden = [](const TaskbarFrame& frame) { return Is(frame.background->fill, 0) && Is(frame.background->stroke, 0) && Is(frame.edge, 0); };
	const auto back = [](const TaskbarFrame& frame) { return Is(frame.background->fill, 1) && Is(frame.background->stroke, .7) && Is(frame.edge, 1); };

	auto thread = start();
	Check(Until([&] { return hidden(*first); }), "the background of the taskbar goes away");
	Check(Is(first->other, 1), "other parts of the taskbar stay");
	Check(Is(preview->fill, 1) && Is(preview->stroke, .7), "the previews keep their background");

	first->background->fill.Opacity(1.);
	Check(Until([&] { return hidden(*first); }, 1000), "it stays away when Explorer puts it back");

	const auto second = winrt::make_self<TaskbarFrame>();
	Bar other{ L"Shell_SecondaryTrayWnd", *second };
	Check(Until([&] { return hidden(*second); }), "a taskbar on a second screen follows");

	SetEvent(host);
	Check(Until([&] { return back(*first) && back(*second); }), "everything comes back when the service ends");
	Check(Until([&] { return WaitForSingleObject(thread, 0) == WAIT_OBJECT_0; }), "and its thread ends");
	first->background->fill.Opacity(.5);
	Check(!Until([&] { return !Is(first->background->fill, .5); }, 300), "nothing interferes while it is off");
	first->background->fill.Opacity(1.);

	ResetEvent(host);
	thread = start();
	Check(Until([&] { return hidden(*first) && hidden(*second); }), "it can be switched on again");
	DestroyWindow(other.window);
	SetEvent(host);
	Check(Until([&] { return back(*first) && WaitForSingleObject(thread, 0) == WAIT_OBJECT_0; }), "a screen that was unplugged does no harm");
	fflush(g_log);
	return g_failed;
}

long ServeProcess(unsigned long processId, const wchar_t* path);

// The stand-in as a process of its own, served from outside as the real Explorer will be.
int TryServed(const std::wstring& dll, const std::wstring& self)
{
	winrt::init_apartment(winrt::apartment_type::single_threaded);
	for (const auto name : { L"Shell_TrayWnd", L"Preview" })
	{
		WNDCLASSW windowClass{ .lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(nullptr), .lpszClassName = name };
		RegisterClassW(&windowClass);
	}
	const auto manager = xaml::Hosting::WindowsXamlManager::InitializeForCurrentThread();
	const auto frame = winrt::make_self<TaskbarFrame>();
	Bar bar{ L"Shell_TrayWnd", *frame };
	const auto hidden = [&] { return Is(frame->background->fill, 0) && Is(frame->background->stroke, 0); };
	const auto back = [&] { return Is(frame->background->fill, 1) && Is(frame->background->stroke, .7); };
	for (const auto round : { "first", "second" })
	{
		auto line = L"\"" + self + L"\" serve " + std::to_wstring(GetCurrentProcessId()) + L" \"" + dll + L"\"";
		STARTUPINFOW startup{ .cb = sizeof(startup) };
		PROCESS_INFORMATION service;
		if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &service)) return Check(false, "the service starts"), 1;
		Check(Until(hidden), (std::string{ round } + " service: reaches the taskbar from outside").c_str());
		TerminateProcess(service.hProcess, 7);	// the hard way, as in a crash
		Check(Until(back), (std::string{ round } + " service: killed, and the taskbar is normal again").c_str());
	}
	return g_failed;
}

int wmain(int argc, wchar_t** argv)
{
	if (argc == 4 && !wcscmp(argv[1], L"serve"))
	{
		const auto result = ServeProcess(wcstoul(argv[2], nullptr, 10), argv[3]);
		if (FAILED(result)) return result;
		Sleep(30000);
		return 0;
	}
	wchar_t self[MAX_PATH];
	GetModuleFileNameW(nullptr, self, MAX_PATH);
	const std::wstring folder{ self, static_cast<size_t>(wcsrchr(self, L'\\') - self) };
	const auto log = folder + L"\\TaskbarTest.txt";
	if (argc > 1)
	{
		_wfopen_s(&g_log, log.c_str(), L"w");
		int failed = 1;
		try { failed = argc > 2 ? TryServed(argv[1], self) : Try(argv[1]); }
		catch (const winrt::hresult_error& e) { fprintf(g_log, "FAILED  error %08X\n", static_cast<unsigned>(e.code())); }
		fprintf(g_log, failed ? "FAILED\n" : "OK\n");
		fclose(g_log);
		ExitProcess(failed);
	}
	wchar_t name[] = L"LiquidTaskbarTest";
	const auto desktop = CreateDesktopW(name, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
	int failed = !desktop;
	for (const auto how : { L"", L" served" })
	{
		DeleteFileW(log.c_str());
		STARTUPINFOW startup{ .cb = sizeof(startup), .lpDesktop = name };
		PROCESS_INFORMATION process;
		auto line = L"\"" + std::wstring{ self } + L"\" \"" + folder + L"\\app\\LiquidTaskbar.dll\"" + how;
		if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return printf("could not start\n"), 1;
		DWORD code = 1;
		if (WaitForSingleObject(process.hProcess, 45000) == WAIT_TIMEOUT) TerminateProcess(process.hProcess, 1), printf("took too long\n");
		GetExitCodeProcess(process.hProcess, &code);
		FILE* file;
		char text[256];
		if (!_wfopen_s(&file, log.c_str(), L"r")) { while (fgets(text, sizeof(text), file)) printf("%s", text); fclose(file); }
		if (code) printf("exit %08lX\n", code), failed = 1;
	}
	return failed;
}

#include "pch.h"
#include "TaskbarGlass.hpp"
#include "HookHelper.hpp"
#include "Util.hpp"

using namespace OpenGlass;
namespace OpenGlass::TaskbarGlass
{
	constexpr DWORD c_patience = 10000;
	struct CServed
	{
		DWORD processId;
		DWORD sessionId;
		std::chrono::steady_clock::time_point time;
		wil::unique_handle process;
	};
	std::vector<CServed> g_served;
	std::unordered_map<DWORD, int> g_earlyDeaths;

	HRESULT StartRemoteThread(HANDLE process, void* routine, void* parameter, wil::unique_handle& thread);
	HRESULT Serve(DWORD processId, HANDLE process, const std::wstring& path);
}

HRESULT TaskbarGlass::StartRemoteThread(HANDLE process, void* routine, void* parameter, wil::unique_handle& thread)
{
	RETURN_IF_NTSTATUS_FAILED(NtCreateThreadEx(
		thread.put(), THREAD_ALL_ACCESS, nullptr, process,
		reinterpret_cast<PUSER_THREAD_START_ROUTINE>(routine), parameter,
		0, 0, 0, 0, nullptr
	));
	return S_OK;
}

HRESULT TaskbarGlass::Serve(DWORD processId, HANDLE process, const std::wstring& path)
{
	// Where the entry point lies inside the file.
	wil::unique_hmodule image{ LoadLibraryExW(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES) };
	RETURN_LAST_ERROR_IF_NULL(image);
	const auto entry = GetProcAddress(image.get(), "LiquidTaskbarRun");
	RETURN_LAST_ERROR_IF_NULL(entry);
	const auto offset = reinterpret_cast<ULONG_PTR>(entry) - reinterpret_cast<ULONG_PTR>(image.get());

	// It stays loaded when the glass is switched off, so it may be there already.
	auto remoteBase = HookHelper::GetRemoteModuleBase(processId, path.c_str());
	if (!remoteBase)
	{
		const auto size = (path.size() + 1) * sizeof(WCHAR);
		const auto remotePath = VirtualAllocEx(process, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
		RETURN_LAST_ERROR_IF_NULL(remotePath);
		auto freePath = wil::scope_exit([&] { LOG_IF_WIN32_BOOL_FALSE(VirtualFreeEx(process, remotePath, 0, MEM_RELEASE)); });
		RETURN_IF_WIN32_BOOL_FALSE(WriteProcessMemory(process, remotePath, path.c_str(), size, nullptr));

		wil::unique_handle thread;
		RETURN_IF_FAILED(StartRemoteThread(process, GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"), remotePath, thread));
		if (WaitForSingleObject(thread.get(), c_patience) != WAIT_OBJECT_0)
		{
			// A frozen Explorer may still want to read it later.
			freePath.release();
			RETURN_WIN32(ERROR_TIMEOUT);
		}
		remoteBase = HookHelper::GetRemoteModuleBase(processId, path.c_str());
		RETURN_HR_IF_NULL(HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND), remoteBase);
	}

	// Explorer only gets to see when this service ends, nothing else.
	HANDLE remoteSelf{};
	RETURN_IF_WIN32_BOOL_FALSE(DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), process, &remoteSelf, SYNCHRONIZE, FALSE, 0));
	wil::unique_handle thread;
	const auto result = StartRemoteThread(process, reinterpret_cast<BYTE*>(remoteBase) + offset, remoteSelf, thread);
	if (FAILED(result))
	{
		DuplicateHandle(process, remoteSelf, nullptr, nullptr, 0, FALSE, DUPLICATE_CLOSE_SOURCE);
	}
	return result;
}

void TaskbarGlass::Visit(DWORD sessionId) try
{
	static const auto s_path = []() static -> std::wstring
	{
		auto path = std::filesystem::path{ Util::g_thisModulePath }.parent_path() / L"LiquidTaskbar.dll";
		return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ? std::wstring{} : path.wstring();
	}();
	static const auto s_explorer = wil::ExpandEnvironmentStringsW<std::wstring, MAX_PATH>(L"%WINDIR%\\explorer.exe");
	if (s_path.empty())
	{
		return;
	}

	// An Explorer that falls over soon after our visit, twice, is left alone until the service starts again.
	std::erase_if(g_served, [](const CServed& served) static
	{
		DWORD exitCode{ STILL_ACTIVE };
		if (!GetExitCodeProcess(served.process.get(), &exitCode) || exitCode == STILL_ACTIVE)
		{
			return false;
		}
		if (static_cast<LONG>(exitCode) < 0 && std::chrono::steady_clock::now() - served.time < std::chrono::seconds{ 60 })
		{
			++g_earlyDeaths[served.sessionId];
		}
		return true;
	});
	if (g_earlyDeaths[sessionId] >= 2)
	{
		return;
	}

	wil::unique_handle snapshot{ CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) };
	PROCESSENTRY32W entry{ sizeof(entry) };
	for (auto more = Process32FirstW(snapshot.get(), &entry); more; more = Process32NextW(snapshot.get(), &entry))
	{
		DWORD session{};
		if (
			_wcsicmp(entry.szExeFile, L"explorer.exe") ||
			!ProcessIdToSessionId(entry.th32ProcessID, &session) || session != sessionId ||
			std::ranges::any_of(g_served, [&](const CServed& served) { return served.processId == entry.th32ProcessID; })
		)
		{
			continue;
		}
		wil::unique_handle process{ OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE, FALSE, entry.th32ProcessID) };
		if (!process)
		{
			continue;
		}
		if (const auto path = wil::QueryFullProcessImageNameW<std::wstring, MAX_PATH>(process.get()); _wcsicmp(path.c_str(), s_explorer.c_str()))
		{
			continue;
		}
		LOG_IF_FAILED(Serve(entry.th32ProcessID, process.get(), s_path));
		g_served.emplace_back(entry.th32ProcessID, sessionId, std::chrono::steady_clock::now(), std::move(process));
	}
}
CATCH_LOG()

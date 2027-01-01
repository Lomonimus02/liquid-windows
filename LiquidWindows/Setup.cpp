#include "Setup.hpp"
#include "resource.h"
#include <aclapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <propkey.h>
#include <wil/stl.h>
#include <wil/resource.h>
#include <wil/result.h>
#include <wil/com.h>
#include <wil/win32_helpers.h>
#include <filesystem>
#include <vector>

#include "ServiceHandler.h"

namespace fs = std::filesystem;

namespace
{
	constexpr PCWSTR c_name = L"Liquid Windows";
	constexpr PCWSTR c_switchKey = L"SOFTWARE\\Liquid Windows";
	constexpr PCWSTR c_settingsKey = L"SOFTWARE\\Microsoft\\Windows\\DWM";
	constexpr PCWSTR c_uninstallKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Liquid Windows";
	constexpr PCWSTR c_otherService = L"OpenGlassHost";
	constexpr PCWSTR c_settings[]{ L"LiquidGlass", L"LiquidFrost", L"LiquidTint" };
	constexpr HRESULT c_otherInstalled = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x201);
	constexpr HRESULT c_wrongWindows = MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, 0x202);

	// S-1-5-90-0 is the account group of the compositor.
	constexpr PCWSTR c_programAccess = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)(A;OICI;0x1200a9;;;S-1-5-90-0)";
	constexpr PCWSTR c_symbolAccess = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;BU)(A;OICI;0x1301bf;;;S-1-5-90-0)";
	// Whoever sits at the computer may start and stop the glass and remember the choice, and nothing more.
	constexpr PCWSTR c_serviceAccess = L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWRPWPLOCRRC;;;IU)(A;;CCLCSWLOCRRC;;;SU)";
	constexpr PCWSTR c_switchAccess = L"O:BAD:P(A;;KA;;;SY)(A;;KA;;;BA)(A;;KR;;;BU)(A;;0x2001b;;;IU)";

	fs::path KnownFolder(REFKNOWNFOLDERID id)
	{
		wil::unique_cotaskmem_string path;
		THROW_IF_FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path));
		return path.get();
	}
	fs::path ProgramFolder() { return KnownFolder(FOLDERID_ProgramFiles) / c_name; }
	fs::path DataFolder() { return KnownFolder(FOLDERID_ProgramData) / L"OpenGlass"; }
	fs::path OpenLink() { return KnownFolder(FOLDERID_CommonPrograms) / L"Liquid Windows.lnk"; }
	fs::path SwitchLink() { return KnownFolder(FOLDERID_CommonPrograms) / L"Liquid Windows on or off.lnk"; }
	fs::path Self() { return wil::GetModuleFileNameW<std::wstring>(nullptr); }

	wil::unique_hlocal_security_descriptor Access(PCWSTR text)
	{
		wil::unique_hlocal_security_descriptor descriptor;
		THROW_IF_WIN32_BOOL_FALSE(ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &descriptor, nullptr));
		return descriptor;
	}

	void MakeFolder(const fs::path& path, PCWSTR access)
	{
		const auto descriptor = Access(access);
		SECURITY_ATTRIBUTES attributes{ sizeof(attributes), descriptor.get(), FALSE };
		if (CreateDirectoryW(path.c_str(), &attributes)) return;
		THROW_LAST_ERROR_IF(GetLastError() != ERROR_ALREADY_EXISTS);
		// It was there before: make sure it is a real folder and nobody else can change what is in it.
		const auto found = GetFileAttributesW(path.c_str());
		THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_DIRECTORY), found == INVALID_FILE_ATTRIBUTES || !(found & FILE_ATTRIBUTE_DIRECTORY) || (found & FILE_ATTRIBUTE_REPARSE_POINT));
		PSID owner;
		PACL list;
		BOOL present, defaulted;
		THROW_IF_WIN32_BOOL_FALSE(GetSecurityDescriptorOwner(descriptor.get(), &owner, &defaulted));
		THROW_IF_WIN32_BOOL_FALSE(GetSecurityDescriptorDacl(descriptor.get(), &present, &list, &defaulted));
		THROW_IF_WIN32_ERROR(SetNamedSecurityInfoW(const_cast<PWSTR>(path.c_str()), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, owner, nullptr, list, nullptr));
	}

	// A file in use cannot be deleted, but it can be moved out of the way until the next restart.
	void Discard(const fs::path& path)
	{
		if (DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) return;
		static int s_count;
		const auto aside = KnownFolder(FOLDERID_Windows) / L"Temp" / (L"LiquidWindows-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++s_count) + L".old");
		THROW_IF_WIN32_BOOL_FALSE(MoveFileExW(path.c_str(), aside.c_str(), 0));
		LOG_IF_WIN32_BOOL_FALSE(MoveFileExW(aside.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT));
	}

	void Unpack(int id, const fs::path& path)
	{
		const auto info = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
		THROW_LAST_ERROR_IF_NULL(info);
		const auto data = LockResource(LoadResource(nullptr, info));
		const auto size = SizeofResource(nullptr, info);
		THROW_HR_IF(E_UNEXPECTED, !data || !size);
		Discard(path);
		wil::unique_hfile file{ CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr) };
		THROW_LAST_ERROR_IF(!file);
		DWORD written;
		THROW_IF_WIN32_BOOL_FALSE(WriteFile(file.get(), data, size, &written, nullptr));
		THROW_HR_IF(E_FAIL, written != size);
	}

	wil::unique_schandle OpenManager(DWORD access)
	{
		wil::unique_schandle manager{ OpenSCManagerW(nullptr, nullptr, access) };
		THROW_LAST_ERROR_IF_NULL(manager);
		return manager;
	}
	DWORD CurrentState(SC_HANDLE service)
	{
		SERVICE_STATUS status{};
		THROW_IF_WIN32_BOOL_FALSE(QueryServiceStatus(service, &status));
		return status.dwCurrentState;
	}
	void WaitFor(SC_HANDLE service, DWORD state)
	{
		for (int i = 0; i < 300; ++i, Sleep(100))
		{
			const auto now = CurrentState(service);
			if (now == state) return;
			THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE), state == SERVICE_RUNNING && now == SERVICE_STOPPED);
		}
		THROW_WIN32(ERROR_SERVICE_REQUEST_TIMEOUT);
	}
	void Stop(SC_HANDLE service)
	{
		SERVICE_STATUS status;
		if (CurrentState(service) == SERVICE_STOPPED) return;
		if (!ControlService(service, SERVICE_CONTROL_STOP, &status)) THROW_LAST_ERROR_IF(GetLastError() != ERROR_SERVICE_NOT_ACTIVE && GetLastError() != ERROR_SERVICE_CANNOT_ACCEPT_CTRL);
		WaitFor(service, SERVICE_STOPPED);
	}

	void MakeLink(const fs::path& link, const fs::path& target, PCWSTR arguments, PCWSTR description, WORD hotkey)
	{
		const auto shell = wil::CoCreateInstance<ShellLink, IShellLinkW>();
		THROW_IF_FAILED(shell->SetPath(target.c_str()));
		THROW_IF_FAILED(shell->SetArguments(arguments));
		THROW_IF_FAILED(shell->SetDescription(description));
		if (hotkey) THROW_IF_FAILED(shell->SetHotkey(hotkey));
		THROW_IF_FAILED(wil::com_query<IPersistFile>(shell)->Save(link.c_str(), TRUE));
	}

	void CheckWindows()
	{
		USHORT process, machine;
		THROW_IF_WIN32_BOOL_FALSE(IsWow64Process2(GetCurrentProcess(), &process, &machine));
		OSVERSIONINFOW version{ sizeof(version) };
		reinterpret_cast<LONG(WINAPI*)(OSVERSIONINFOW*)>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))(&version);
		THROW_HR_IF(c_wrongWindows, machine != IMAGE_FILE_MACHINE_AMD64 || version.dwBuildNumber < 22000 || version.dwBuildNumber >= 28000);
	}

	void Remember(bool on)
	{
		wil::unique_hkey key;
		THROW_IF_WIN32_ERROR(RegOpenKeyExW(HKEY_LOCAL_MACHINE, c_switchKey, 0, KEY_SET_VALUE, &key));
		const DWORD off = !on;
		THROW_IF_WIN32_ERROR(RegSetValueExW(key.get(), L"Off", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&off), sizeof(off)));
	}
}

Setup::State Setup::GetState() try
{
	const auto manager = OpenManager(SC_MANAGER_CONNECT);
	wil::unique_schandle service{ OpenServiceW(manager.get(), c_serviceName, SERVICE_QUERY_STATUS) };
	if (!service) return State::Missing;
	const auto state = CurrentState(service.get());
	return state == SERVICE_RUNNING ? State::On : state == SERVICE_STOPPED ? State::Off : State::Busy;
}
catch (...)
{
	return State::Missing;
}

HRESULT Setup::Switch(bool on) try
{
	const auto manager = OpenManager(SC_MANAGER_CONNECT);
	wil::unique_schandle service{ OpenServiceW(manager.get(), c_serviceName, SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP) };
	THROW_LAST_ERROR_IF_NULL(service);
	Remember(on);
	if (on)
	{
		if (!StartServiceW(service.get(), 0, nullptr)) THROW_LAST_ERROR_IF(GetLastError() != ERROR_SERVICE_ALREADY_RUNNING);
		WaitFor(service.get(), SERVICE_RUNNING);
	}
	else Stop(service.get());
	return S_OK;
}
CATCH_RETURN()

DWORD Setup::GetSetting(PCWSTR name, DWORD fallback)
{
	DWORD value, size = sizeof(value);
	return RegGetValueW(HKEY_CURRENT_USER, c_settingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) ? fallback : value;
}

static void ShowSettings()
{
	// The compositor reads its settings again when it hears this.
	if (const auto window = FindWindowW(L"Dwm", nullptr)) SendMessageTimeoutW(window, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 1000, nullptr);
}

void Setup::SetSetting(PCWSTR name, DWORD value)
{
	RegSetKeyValueW(HKEY_CURRENT_USER, c_settingsKey, name, REG_DWORD, &value, sizeof(value));
	if (GetState() == State::On) ShowSettings();
}

void Setup::ForgetSettings()
{
	for (const auto name : c_settings) RegDeleteKeyValueW(HKEY_CURRENT_USER, c_settingsKey, name);
}

HRESULT Setup::RunElevated(PCWSTR argument) try
{
	const auto self = Self();
	SHELLEXECUTEINFOW info{ sizeof(info), SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI };
	info.lpVerb = L"runas";
	info.lpFile = self.c_str();
	info.lpParameters = argument;
	info.nShow = SW_SHOWNORMAL;
	RETURN_IF_WIN32_BOOL_FALSE(ShellExecuteExW(&info));
	wil::unique_handle process{ info.hProcess };
	RETURN_HR_IF_NULL(E_UNEXPECTED, process);
	DWORD code;
	WaitForSingleObject(process.get(), INFINITE);
	RETURN_IF_WIN32_BOOL_FALSE(GetExitCodeProcess(process.get(), &code));
	return static_cast<HRESULT>(code);
}
CATCH_RETURN()

std::wstring Setup::Explain(HRESULT result)
{
	if (result == c_otherInstalled) return L"OpenGlass is installed. Remove it first: only one can run.";
	if (result == c_wrongWindows) return L"This version needs 64-bit Windows 11 (builds 22000 to 27999).";
	if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return L"Nothing was changed.";
	wchar_t code[16];
	swprintf_s(code, L"%08X", static_cast<unsigned>(result));
	return L"That did not work (error " + std::wstring{ code } + L").";
}

HRESULT Setup::Install() try
{
	CheckWindows();
	const auto manager = OpenManager(SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
	// The original OpenGlass hooks the same places; two of them would trip over each other.
	THROW_HR_IF(c_otherInstalled, !!wil::unique_schandle{ OpenServiceW(manager.get(), c_otherService, SERVICE_QUERY_STATUS) });

	constexpr DWORD access = SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP | SERVICE_CHANGE_CONFIG | WRITE_DAC;
	wil::unique_schandle service{ OpenServiceW(manager.get(), c_serviceName, access) };
	if (service) Stop(service.get());

	const auto folder = ProgramFolder(), self = Self(), app = folder / L"LiquidWindows.exe";
	MakeFolder(folder, c_programAccess);
	MakeFolder(DataFolder(), c_programAccess);
	MakeFolder(DataFolder() / L"symbols", c_symbolAccess);
	Unpack(IDR_GLASS, folder / L"OpenGlass.dll");
	Unpack(IDR_HOST, folder / L"OpenGlassHost.exe");
	Unpack(IDR_TASKBAR, folder / L"LiquidTaskbar.dll");
	if (std::error_code error; !fs::equivalent(self, app, error))
	{
		Discard(app);
		THROW_IF_WIN32_BOOL_FALSE(CopyFileW(self.c_str(), app.c_str(), TRUE));
	}

	{
		const auto descriptor = Access(c_switchAccess);
		SECURITY_ATTRIBUTES attributes{ sizeof(attributes), descriptor.get(), FALSE };
		wil::unique_hkey key;
		THROW_IF_WIN32_ERROR(RegCreateKeyExW(HKEY_LOCAL_MACHINE, c_switchKey, 0, nullptr, 0, KEY_SET_VALUE | WRITE_DAC | WRITE_OWNER, &attributes, &key, nullptr));
		THROW_IF_WIN32_ERROR(RegSetKeySecurity(key.get(), DACL_SECURITY_INFORMATION, descriptor.get()));
		Remember(true);
	}

	const auto command = L"\"" + (folder / L"OpenGlassHost.exe").wstring() + L"\"";
	if (!service)
	{
		service.reset(CreateServiceW(manager.get(), c_serviceName, c_serviceDesc, access, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr));
		THROW_LAST_ERROR_IF_NULL(service);
	}
	else THROW_IF_WIN32_BOOL_FALSE(ChangeServiceConfigW(service.get(), SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, c_serviceDesc));
	wchar_t about[] = L"Draws window frames and the taskbar as liquid glass. Stop it to get the normal Windows look back.";
	SERVICE_DESCRIPTIONW description{ about };
	LOG_IF_WIN32_BOOL_FALSE(ChangeServiceConfig2W(service.get(), SERVICE_CONFIG_DESCRIPTION, &description));
	THROW_IF_WIN32_BOOL_FALSE(SetServiceObjectSecurity(service.get(), DACL_SECURITY_INFORMATION, Access(c_serviceAccess).get()));

	MakeLink(OpenLink(), app, L"", L"Liquid glass for window frames and the taskbar", 0);
	MakeLink(SwitchLink(), app, L"/switch", L"Turns the liquid glass on or off (Ctrl+Alt+G)", MAKEWORD('G', HOTKEYF_CONTROL | HOTKEYF_ALT));

	{
		wil::unique_hkey key;
		THROW_IF_WIN32_ERROR(RegCreateKeyExW(HKEY_LOCAL_MACHINE, c_uninstallKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr));
		const auto text = [&](PCWSTR name, const std::wstring& value) { THROW_IF_WIN32_ERROR(RegSetValueExW(key.get(), name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)))); };
		const auto number = [&](PCWSTR name, DWORD value) { THROW_IF_WIN32_ERROR(RegSetValueExW(key.get(), name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value))); };
		text(L"DisplayName", c_name);
		text(L"DisplayVersion", L"" LIQUID_VERSION_TEXT);
		text(L"Publisher", L"Liquid Windows (based on OpenGlass)");
		text(L"DisplayIcon", app.wstring());
		text(L"UninstallString", L"\"" + app.wstring() + L"\" /remove");
		number(L"NoModify", 1);
		number(L"NoRepair", 1);
		number(L"EstimatedSize", 3000);
	}

	if (!StartServiceW(service.get(), 0, nullptr)) THROW_LAST_ERROR();
	WaitFor(service.get(), SERVICE_RUNNING);
	return S_OK;
}
CATCH_RETURN()

HRESULT Setup::Remove() try
{
	{
		const auto manager = OpenManager(SC_MANAGER_CONNECT);
		if (wil::unique_schandle service{ OpenServiceW(manager.get(), c_serviceName, SERVICE_QUERY_STATUS | SERVICE_STOP | DELETE) })
		{
			Stop(service.get());
			THROW_IF_WIN32_BOOL_FALSE(DeleteService(service.get()));
		}
		else THROW_LAST_ERROR_IF(GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST);
	}
	Discard(OpenLink());
	Discard(SwitchLink());
	const auto folder = ProgramFolder();
	for (const auto name : { L"OpenGlass.dll", L"OpenGlassHost.exe", L"LiquidTaskbar.dll", L"LiquidWindows.exe" }) Discard(folder / name);
	RemoveDirectoryW(folder.c_str());
	// Only what this app keeps there: Microsoft's public symbol files it downloaded.
	std::error_code error;
	fs::remove_all(DataFolder() / L"symbols", error);
	RemoveDirectoryW(DataFolder().c_str());
	RegDeleteTreeW(HKEY_LOCAL_MACHINE, c_switchKey);
	RegDeleteTreeW(HKEY_LOCAL_MACHINE, c_uninstallKey);
	return S_OK;
}
CATCH_RETURN()

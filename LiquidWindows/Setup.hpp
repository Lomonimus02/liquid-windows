#pragma once
#include <windows.h>
#include <string>

// Everything that touches the computer: putting the app in place, switching it, taking it away.
namespace Setup
{
	enum class State { Missing, Off, On, Busy };

	// Without administrator rights
	State GetState();
	HRESULT Switch(bool on);					// turns the glass on or off, and remembers it for the next start
	DWORD GetSetting(PCWSTR name, DWORD fallback);
	void SetSetting(PCWSTR name, DWORD value);	// shows at once
	void ForgetSettings();
	HRESULT RunElevated(PCWSTR argument);		// starts this program again as administrator and waits for it
	std::wstring Explain(HRESULT result);

	// As administrator
	HRESULT Install();
	HRESULT Remove();
}

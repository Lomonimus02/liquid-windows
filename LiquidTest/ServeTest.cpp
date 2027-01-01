// The very code the service uses to bring LiquidTaskbar.dll into Explorer, pointed at the stand-in of TaskbarTest.
#include "pch.h"
#include "../OpenGlass/TaskbarGlass.cpp"

long ServeProcess(unsigned long processId, const wchar_t* path)
{
	wil::unique_handle process{ OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE, FALSE, processId) };
	return process ? TaskbarGlass::Serve(processId, process.get(), path) : E_ACCESSDENIED;
}

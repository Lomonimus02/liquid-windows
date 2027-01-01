#pragma once
#include "framework.hpp"
#include "cpprt.hpp"

// Service side of LiquidTaskbar.dll: brings it into the Explorer that owns the taskbar.
namespace OpenGlass::TaskbarGlass
{
	// For every session whose compositor already draws our glass; does nothing if Explorer has been served.
	void Visit(DWORD sessionId);
}

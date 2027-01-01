#pragma once
#include <windef.h>

#ifdef OPENGLASS_EXPORTS
#define OPENGLASS_API __declspec(dllexport)
#else
#define OPENGLASS_API __declspec(dllimport)
#endif

#ifdef __cplusplus
constexpr PCWSTR c_serviceName = L"LiquidWindows";
constexpr PCWSTR c_serviceDesc = L"Liquid Windows";
#else
#define SERVICE_NAME L"LiquidWindows"
#define SERVICE_DESC L"Liquid Windows"
#endif

EXTERN_C OPENGLASS_API VOID WINAPI ServiceMain(
	DWORD dwNumServicesArgs,
	LPWSTR* lpServiceArgVectors
);

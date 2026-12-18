// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// Windows 7 port: run-time resolution of Windows 8+ path APIs, with fallbacks.
// (The placeholder memory API lives in WinHostSys.cpp next to its only user.)

#include "common/Windows/Win7Compat.h"

#include <cwctype>
#include <cwchar>
#include <pathcch.h>
#include <string>

namespace
{
	using PFN_PathCchCanonicalizeEx = HRESULT(WINAPI*)(PWSTR, size_t, PCWSTR, ULONG);
	using PFN_PathCchSkipRoot = HRESULT(WINAPI*)(PCWSTR, PCWSTR*);

	struct PathAPI
	{
		PFN_PathCchCanonicalizeEx canonicalize_ex = nullptr;
		PFN_PathCchSkipRoot skip_root = nullptr;
	};

	const PathAPI& GetPathAPI()
	{
		static const PathAPI s_api = []() {
			PathAPI api;
			// The API set only exists on Windows 8+; LoadLibrary simply fails on Windows 7.
			const HMODULE module = LoadLibraryW(L"api-ms-win-core-path-l1-1-0.dll");
			if (module)
			{
				api.canonicalize_ex = reinterpret_cast<PFN_PathCchCanonicalizeEx>(GetProcAddress(module, "PathCchCanonicalizeEx"));
				api.skip_root = reinterpret_cast<PFN_PathCchSkipRoot>(GetProcAddress(module, "PathCchSkipRoot"));
			}
			return api;
		}();
		return s_api;
	}

	bool IsSeparator(wchar_t ch)
	{
		return (ch == L'\\' || ch == L'/');
	}

	PCWSTR SkipComponent(PCWSTR p)
	{
		while (*p != L'\0' && !IsSeparator(*p))
			p++;
		return p;
	}

	PCWSTR SkipSeparator(PCWSTR p)
	{
		return IsSeparator(*p) ? (p + 1) : p;
	}

	// "server\share\" part of a UNC path, p points at "server".
	HRESULT SkipUNCServerShare(PCWSTR p, PCWSTR* root_end)
	{
		p = SkipComponent(p);
		if (*p == L'\0')
			return E_INVALIDARG; // need at least a share
		p = SkipSeparator(p);
		p = SkipComponent(p);
		*root_end = SkipSeparator(p);
		return S_OK;
	}

	bool IsDriveSpec(PCWSTR p)
	{
		return (std::iswalpha(p[0]) && p[1] == L':');
	}

	// Mirrors the documented PathCchSkipRoot() results:
	//   "C:\a" -> "a", "C:a" -> "a", "\a" -> "a", "\\server\share\a" -> "a",
	//   "\\?\C:\a" -> "a", "\\?\UNC\server\share\a" -> "a", "\\?\Volume{...}\a" -> "a".
	HRESULT FallbackSkipRoot(PCWSTR path, PCWSTR* root_end)
	{
		if (!path || !root_end)
			return E_INVALIDARG;

		PCWSTR p = path;
		if (std::wcsncmp(p, L"\\\\?\\", 4) == 0)
		{
			p += 4;
			if (_wcsnicmp(p, L"UNC\\", 4) == 0)
				return SkipUNCServerShare(p + 4, root_end);
			if (IsDriveSpec(p))
			{
				*root_end = SkipSeparator(p + 2);
				return S_OK;
			}
			// Volume GUID or other device path: the first component is the root.
			p = SkipComponent(p);
			*root_end = SkipSeparator(p);
			return S_OK;
		}

		if (IsSeparator(p[0]) && IsSeparator(p[1]))
			return SkipUNCServerShare(p + 2, root_end);

		if (IsDriveSpec(p))
		{
			*root_end = SkipSeparator(p + 2);
			return S_OK;
		}

		if (IsSeparator(p[0]))
		{
			*root_end = p + 1;
			return S_OK;
		}

		return E_INVALIDARG;
	}

	HRESULT FallbackCanonicalizeEx(PWSTR out, size_t out_chars, PCWSTR in, ULONG flags)
	{
		if (!out || !in || out_chars == 0)
			return E_INVALIDARG;

		// GetFullPathNameW() resolves "." and "..", and turns '/' into '\'. Paths already in "\\?\" form
		// are passed through unchanged, like PathCchCanonicalizeEx() does for them.
		const DWORD needed = GetFullPathNameW(in, 0, nullptr, nullptr);
		if (needed == 0)
			return HRESULT_FROM_WIN32(GetLastError());

		std::wstring full(needed, L'\0');
		const DWORD written = GetFullPathNameW(in, needed, full.data(), nullptr);
		if (written == 0 || written >= needed)
			return HRESULT_FROM_WIN32(written == 0 ? GetLastError() : ERROR_INSUFFICIENT_BUFFER);
		full.resize(written);

		std::wstring result;
		const bool want_extended = (flags & PATHCCH_ENSURE_IS_EXTENDED_LENGTH_PATH) != 0;
		if (!want_extended || full.compare(0, 4, L"\\\\?\\") == 0)
			result = std::move(full);
		else if (full.size() >= 2 && full[0] == L'\\' && full[1] == L'\\')
			result = L"\\\\?\\UNC\\" + full.substr(2); // \\server\share -> \\?\UNC\server\share
		else
			result = L"\\\\?\\" + full;

		if (result.size() + 1 > out_chars)
			return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

		std::wmemcpy(out, result.c_str(), result.size() + 1);
		return S_OK;
	}
} // namespace

HRESULT Win7Compat::PathCchCanonicalizeEx(PWSTR out, size_t out_chars, PCWSTR in, ULONG flags)
{
	if (const PFN_PathCchCanonicalizeEx fn = GetPathAPI().canonicalize_ex)
		return fn(out, out_chars, in, flags);
	return FallbackCanonicalizeEx(out, out_chars, in, flags);
}

HRESULT Win7Compat::PathCchSkipRoot(PCWSTR path, PCWSTR* root_end)
{
	if (const PFN_PathCchSkipRoot fn = GetPathAPI().skip_root)
		return fn(path, root_end);
	return FallbackSkipRoot(path, root_end);
}

HRESULT Win7Compat::PathCchSkipRoot(PWSTR path, PWSTR* root_end)
{
	PCWSTR end = nullptr;
	const HRESULT hr = PathCchSkipRoot(static_cast<PCWSTR>(path), &end);
	if (SUCCEEDED(hr))
		*root_end = path + (end - path);
	return hr;
}

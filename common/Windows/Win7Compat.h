// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// Windows 7 port: helpers for Windows 10-only APIs that PCSX2 would otherwise import directly.
// Importing them statically stops the executable from loading on Windows 7 at all, so they are
// resolved at run time instead and callers fall back to older APIs when they are missing.

#pragma once

#include "common/RedtapeWindows.h"

namespace Win7Compat
{
	/// Memory placeholder API (Windows 10 1803+). Used for SharedMemoryMappingArea and the GS wrapped memory.
	struct PlaceholderAPI
	{
		decltype(&::VirtualAlloc2) VirtualAlloc2;
		decltype(&::MapViewOfFile3) MapViewOfFile3;
		decltype(&::UnmapViewOfFile2) UnmapViewOfFile2;
	};

	/// Returns the placeholder API, or nullptr when the OS does not provide working placeholders
	/// (Windows 7/8, or a compatibility layer that exports the names without real support).
	/// The result is probed once and cached.
	const PlaceholderAPI* GetPlaceholderAPI();

	/// PathCchCanonicalizeEx() (Windows 8+). Falls back to GetFullPathNameW() plus the "\\?\" prefix.
	/// Only PATHCCH_ENSURE_IS_EXTENDED_LENGTH_PATH (or no flags) is supported by the fallback.
	HRESULT PathCchCanonicalizeEx(PWSTR out, size_t out_chars, PCWSTR in, ULONG flags);

	/// PathCchSkipRoot() (Windows 8+). Falls back to parsing drive, UNC and "\\?\" roots by hand.
	HRESULT PathCchSkipRoot(PCWSTR path, PCWSTR* root_end);
	HRESULT PathCchSkipRoot(PWSTR path, PWSTR* root_end);
} // namespace Win7Compat

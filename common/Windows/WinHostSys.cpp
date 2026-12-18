// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "common/HostSys.h"
#include "common/AlignedMalloc.h"
#include "common/Assertions.h"
#include "common/BitUtils.h"
#include "common/Console.h"
#include "common/Error.h"
#include "common/RedtapeWindows.h"
#include "common/StringUtil.h"
#include "common/Windows/Win7Compat.h"

#include "fmt/format.h"

#include <mutex>

namespace
{
	struct PlaceholderAPIState
	{
		Win7Compat::PlaceholderAPI api = {};
		bool available = false;
	};
} // namespace

static PlaceholderAPIState ProbePlaceholderAPI()
{
	PlaceholderAPIState state;

	const HMODULE kernelbase = GetModuleHandleW(L"kernelbase.dll");
	if (!kernelbase)
		return state;

	state.api.VirtualAlloc2 = reinterpret_cast<decltype(state.api.VirtualAlloc2)>(GetProcAddress(kernelbase, "VirtualAlloc2"));
	state.api.MapViewOfFile3 = reinterpret_cast<decltype(state.api.MapViewOfFile3)>(GetProcAddress(kernelbase, "MapViewOfFile3"));
	state.api.UnmapViewOfFile2 = reinterpret_cast<decltype(state.api.UnmapViewOfFile2)>(GetProcAddress(kernelbase, "UnmapViewOfFile2"));
	if (!state.api.VirtualAlloc2 || !state.api.MapViewOfFile3 || !state.api.UnmapViewOfFile2)
		return state;

	// Compatibility layers for Windows 7 (e.g. VxKex) may export these names without real placeholder
	// support, so actually reserve a placeholder and split it before trusting the API.
	static constexpr size_t PROBE_SIZE = 0x20000;
	u8* probe = static_cast<u8*>(state.api.VirtualAlloc2(GetCurrentProcess(), nullptr, PROBE_SIZE,
		MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0));
	if (!probe)
		return state;

	const bool split = VirtualFreeEx(GetCurrentProcess(), probe, PROBE_SIZE / 2, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER) != FALSE;
	VirtualFreeEx(GetCurrentProcess(), probe, 0, MEM_RELEASE);
	if (split)
		VirtualFreeEx(GetCurrentProcess(), probe + PROBE_SIZE / 2, 0, MEM_RELEASE);

	state.available = split;
	return state;
}

const Win7Compat::PlaceholderAPI* Win7Compat::GetPlaceholderAPI()
{
	static const PlaceholderAPIState s_state = ProbePlaceholderAPI();
	return s_state.available ? &s_state.api : nullptr;
}

bool SharedMemoryMappingArea::SupportsPageGranularMapping()
{
	return Win7Compat::GetPlaceholderAPI() != nullptr;
}

// Windows 7 port: allocation granularity, which every legacy mapping must be aligned to (64KB on x64).
static size_t GetAllocationGranularity()
{
	static const size_t s_granularity = []() {
		SYSTEM_INFO si = {};
		GetSystemInfo(&si);
		return static_cast<size_t>(si.dwAllocationGranularity);
	}();
	return s_granularity;
}

// Windows 7 port: reserves a free range at a fixed address. Returns false if something else took it.
static bool ReserveLegacyRange(u8* ptr, size_t size)
{
	if (VirtualAlloc(ptr, size, MEM_RESERVE, PAGE_NOACCESS) == ptr)
		return true;

	Console.Warning("(SharedMemoryMappingArea) Could not re-reserve %p (%zu bytes): %u", ptr, size, GetLastError());
	return false;
}

static DWORD ConvertToWinApi(const PageProtectionMode& mode)
{
	DWORD winmode = PAGE_NOACCESS;

	// Windows has some really bizarre memory protection enumeration that uses bitwise
	// numbering (like flags) but is in fact not a flag value.  *Someone* from the early
	// microsoft days wasn't a very good coder, me thinks.  --air

	if (mode.CanExecute())
	{
		winmode = mode.CanWrite() ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
	}
	else if (mode.CanRead())
	{
		winmode = mode.CanWrite() ? PAGE_READWRITE : PAGE_READONLY;
	}

	return winmode;
}

void HostSys::MemProtect(void* baseaddr, size_t size, const PageProtectionMode& mode)
{
	pxAssert((size & (__pagesize - 1)) == 0);

	DWORD OldProtect; // enjoy my uselessness, yo!
	if (!VirtualProtect(baseaddr, size, ConvertToWinApi(mode), &OldProtect))
		pxFail("VirtualProtect() failed");
}

std::string HostSys::GetFileMappingName(const char* prefix)
{
	const unsigned pid = GetCurrentProcessId();
	return fmt::format("{}_{}", prefix, pid);
}

void* HostSys::CreateSharedMemory(const char* name, size_t size)
{
	return static_cast<void*>(CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
		static_cast<DWORD>(size >> 32), static_cast<DWORD>(size), StringUtil::UTF8StringToWideString(name).c_str()));
}

void HostSys::DestroySharedMemory(void* ptr)
{
	CloseHandle(static_cast<HANDLE>(ptr));
}

size_t HostSys::GetRuntimePageSize()
{
	SYSTEM_INFO si = {};
	GetSystemInfo(&si);
	return si.dwPageSize;
}

size_t HostSys::GetRuntimeCacheLineSize()
{
	DWORD size = 0;
	if (!GetLogicalProcessorInformation(nullptr, &size) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
		return 0;

	std::unique_ptr<SYSTEM_LOGICAL_PROCESSOR_INFORMATION[]> lpi =
		std::make_unique<SYSTEM_LOGICAL_PROCESSOR_INFORMATION[]>(
			(size + (sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) - 1)) / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
	if (!GetLogicalProcessorInformation(lpi.get(), &size))
		return 0;

	u32 max_line_size = 0;
	for (u32 i = 0; i < size / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION); i++)
	{
		if (lpi[i].Relationship == RelationCache)
			max_line_size = std::max<u32>(max_line_size, lpi[i].Cache.LineSize);
	}

	return max_line_size;
}

#ifdef ARCH_ARM64

void HostSys::FlushInstructionCache(void* address, u32 size)
{
	::FlushInstructionCache(GetCurrentProcess(), address, size);
}

#endif

SharedMemoryMappingArea::SharedMemoryMappingArea(u8* base_ptr, size_t size, size_t num_pages)
	: m_base_ptr(base_ptr)
	, m_size(size)
	, m_num_pages(num_pages)
{
	m_placeholder_ranges.emplace(0, size);
}

SharedMemoryMappingArea::~SharedMemoryMappingArea()
{
	pxAssertRel(m_num_mappings == 0, "No mappings left");

	if (m_legacy)
	{
		// Windows 7 port: free ranges are separate reservations. Normally they have been coalesced back
		// into one, but release each in case a re-reservation failed along the way.
		for (const auto& [start, end] : m_placeholder_ranges)
		{
			if (!VirtualFree(OffsetPointer(start), 0, MEM_RELEASE))
				Console.Warning("(SharedMemoryMappingArea) Failed to release range %zx-%zx: %u", start, end, GetLastError());
		}
		return;
	}

	// hopefully this will be okay, and we don't need to coalesce all the placeholders...
	if (!VirtualFreeEx(GetCurrentProcess(), m_base_ptr, 0, MEM_RELEASE))
		pxFailRel("Failed to release shared memory area");
}

SharedMemoryMappingArea::PlaceholderMap::iterator SharedMemoryMappingArea::FindPlaceholder(size_t offset)
{
	if (m_placeholder_ranges.empty())
		return m_placeholder_ranges.end();

	// this will give us an iterator equal or after page
	auto it = m_placeholder_ranges.lower_bound(offset);
	if (it == m_placeholder_ranges.end())
	{
		// check the last page
		it = (++m_placeholder_ranges.rbegin()).base();
	}

	// it's the one we found?
	if (offset >= it->first && offset < it->second)
		return it;

	// otherwise try the one before
	if (it == m_placeholder_ranges.begin())
		return m_placeholder_ranges.end();

	--it;
	if (offset >= it->first && offset < it->second)
		return it;
	else
		return m_placeholder_ranges.end();
}

std::unique_ptr<SharedMemoryMappingArea> SharedMemoryMappingArea::Create(size_t size, bool jit)
{
	pxAssertRel(Common::IsAlignedPow2(size, __pagesize), "Size is page aligned");

	const Win7Compat::PlaceholderAPI* api = Win7Compat::GetPlaceholderAPI();

	// Windows 7 port: without placeholders, the whole area starts out as one ordinary reservation.
	void* alloc = api ?
		api->VirtualAlloc2(GetCurrentProcess(), nullptr, size, MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0) :
		VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
	if (!alloc)
		return nullptr;

	std::unique_ptr<SharedMemoryMappingArea> area(new SharedMemoryMappingArea(static_cast<u8*>(alloc), size, size / __pagesize));
	area->m_legacy = (api == nullptr);
	return area;
}

u8* SharedMemoryMappingArea::Map(void* file_handle, size_t file_offset, void* map_base, size_t map_size, const PageProtectionMode& mode)
{
	pxAssert(static_cast<u8*>(map_base) >= m_base_ptr && static_cast<u8*>(map_base) < (m_base_ptr + m_size));

	if (m_legacy)
		return MapLegacy(file_handle, file_offset, map_base, map_size, mode);

	const Win7Compat::PlaceholderAPI* api = Win7Compat::GetPlaceholderAPI();

	const size_t map_offset = static_cast<u8*>(map_base) - m_base_ptr;
	pxAssert(Common::IsAlignedPow2(map_offset, __pagesize));
	pxAssert(Common::IsAlignedPow2(map_size, __pagesize));

	// should be a placeholder. unless there's some other mapping we didn't free.
	PlaceholderMap::iterator phit = FindPlaceholder(map_offset);
	pxAssertMsg(phit != m_placeholder_ranges.end(), "Page we're mapping is a placeholder");
	pxAssertMsg(map_offset >= phit->first && map_offset < phit->second, "Page is in returned placeholder range");
	pxAssertMsg((map_offset + map_size) <= phit->second, "Page range is in returned placeholder range");

	// do we need to split to the left? (i.e. is there a placeholder before this range)
	const size_t old_ph_end = phit->second;
	if (map_offset != phit->first)
	{
		phit->second = map_offset;

		// split it (i.e. left..start and start..end are now separated)
		if (!VirtualFreeEx(GetCurrentProcess(), OffsetPointer(phit->first),
				(map_offset - phit->first), MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER))
		{
			pxFailRel("Failed to left split placeholder for map");
		}
	}
	else
	{
		// start of the placeholder is getting used, we'll split it right below if there's anything left over
		m_placeholder_ranges.erase(phit);
	}

	// do we need to split to the right? (i.e. is there a placeholder after this range)
	if ((map_offset + map_size) != old_ph_end)
	{
		// split out end..ph_end
		m_placeholder_ranges.emplace(map_offset + map_size, old_ph_end);

		if (!VirtualFreeEx(GetCurrentProcess(), OffsetPointer(map_offset), map_size,
				MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER))
		{
			pxFailRel("Failed to right split placeholder for map");
		}
	}

	// actually do the mapping, replacing the placeholder on the range
	if (file_handle)
	{
		if (!api->MapViewOfFile3(static_cast<HANDLE>(file_handle), GetCurrentProcess(),
				map_base, file_offset, map_size, MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0))
		{
			Console.Error("(SharedMemoryMappingArea) MapViewOfFile3() failed: %u", GetLastError());
			return nullptr;
		}
	}
	else
	{
		if (!api->VirtualAlloc2(GetCurrentProcess(), map_base, map_size, MEM_RESERVE | MEM_COMMIT | MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0))
		{
			Console.Error("(SharedMemoryMappingArea) VirtualAlloc2() failed: %u", GetLastError());
			return nullptr;
		}
	}

	const DWORD prot = ConvertToWinApi(mode);
	if (prot != PAGE_READWRITE)
	{
		DWORD old_prot;
		if (!VirtualProtect(map_base, map_size, prot, &old_prot))
			pxFail("Failed to protect memory mapping");
	}

	m_num_mappings++;
	return static_cast<u8*>(map_base);
}

bool SharedMemoryMappingArea::Unmap(void* map_base, size_t map_size, bool is_file)
{
	pxAssert(static_cast<u8*>(map_base) >= m_base_ptr && static_cast<u8*>(map_base) < (m_base_ptr + m_size));

	const size_t map_offset = static_cast<u8*>(map_base) - m_base_ptr;
	pxAssert(Common::IsAlignedPow2(map_offset, __pagesize));
	pxAssert(Common::IsAlignedPow2(map_size, __pagesize));

	if (m_legacy)
		return UnmapLegacy(map_base, map_size, is_file);

	// unmap the specified range
	if (is_file)
	{
		if (!Win7Compat::GetPlaceholderAPI()->UnmapViewOfFile2(GetCurrentProcess(), map_base, MEM_PRESERVE_PLACEHOLDER))
		{
			Console.Error("(SharedMemoryMappingArea) UnmapViewOfFile2() failed: %u", GetLastError());
			return false;
		}
	}
	else
	{
		// For some reason Windows wants you to alloc with RESERVE | COMMIT but free with just RELEASE
		if (!VirtualFreeEx(GetCurrentProcess(), map_base, map_size, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER))
		{
			Console.Error("(SharedMemoryMappingArea) VirtualFreeEx() failed: %u", GetLastError());
			return false;
		}
	}

	// can we coalesce to the left?
	PlaceholderMap::iterator left_it = (map_offset > 0) ? FindPlaceholder(map_offset - 1) : m_placeholder_ranges.end();
	if (left_it != m_placeholder_ranges.end())
	{
		// the left placeholder should end at our start
		pxAssert(map_offset == left_it->second);
		left_it->second = map_offset + map_size;

		// combine placeholders before and the range we're unmapping, i.e. to the left
		if (!VirtualFreeEx(GetCurrentProcess(), OffsetPointer(left_it->first),
				left_it->second - left_it->first, MEM_RELEASE | MEM_COALESCE_PLACEHOLDERS))
		{
			pxFail("Failed to coalesce placeholders left for unmap");
		}
	}
	else
	{
		// this is a new placeholder
		left_it = m_placeholder_ranges.emplace(map_offset, map_offset + map_size).first;
	}

	// can we coalesce to the right?
	PlaceholderMap::iterator right_it = ((map_offset + map_size) < m_size) ? FindPlaceholder(map_offset + map_size) : m_placeholder_ranges.end();
	if (right_it != m_placeholder_ranges.end())
	{
		// should start at our end
		pxAssert(right_it->first == (map_offset + map_size));
		left_it->second = right_it->second;
		m_placeholder_ranges.erase(right_it);

		// combine our placeholder and the next, i.e. to the right
		if (!VirtualFreeEx(GetCurrentProcess(), OffsetPointer(left_it->first),
				left_it->second - left_it->first, MEM_RELEASE | MEM_COALESCE_PLACEHOLDERS))
		{
			pxFail("Failed to coalescae placeholders right for unmap");
		}
	}

	m_num_mappings--;
	return true;
}

// Windows 7 port: mapping without placeholders. Each free range is its own reservation. To map, the
// reservation covering the range is released, the view is placed at the now-free fixed address, and
// whatever is left of the free range on either side is reserved again. Windows only allows views at
// allocation granularity (64KB) here, which is fine for the main memory map but not for fastmem's
// 4KB pages, so fastmem is turned off on these systems (see SupportsPageGranularMapping()).
// Another thread could in theory allocate in the brief window between release and map; that makes the
// map fail with an error rather than corrupt anything. Needs proper testing.
u8* SharedMemoryMappingArea::MapLegacy(void* file_handle, size_t file_offset, void* map_base, size_t map_size, const PageProtectionMode& mode)
{
	const size_t granularity = GetAllocationGranularity();
	const size_t map_offset = static_cast<u8*>(map_base) - m_base_ptr;
	if ((map_offset % granularity) != 0 || (map_size % granularity) != 0 || (file_handle && (file_offset % granularity) != 0))
	{
		Console.Error("(SharedMemoryMappingArea) Cannot map %zu bytes at offset %zx (file offset %zx): "
					  "this Windows version needs %zu byte alignment.",
			map_size, map_offset, file_offset, granularity);
		return nullptr;
	}

	PlaceholderMap::iterator phit = FindPlaceholder(map_offset);
	if (phit == m_placeholder_ranges.end() || (map_offset + map_size) > phit->second)
	{
		Console.Error("(SharedMemoryMappingArea) Range %zx-%zx is not free.", map_offset, map_offset + map_size);
		return nullptr;
	}

	const size_t free_start = phit->first;
	const size_t free_end = phit->second;

	if (!VirtualFree(OffsetPointer(free_start), 0, MEM_RELEASE))
	{
		Console.Error("(SharedMemoryMappingArea) Failed to release reservation %zx-%zx: %u", free_start, free_end, GetLastError());
		return nullptr;
	}

	void* mapped;
	if (file_handle)
	{
		mapped = MapViewOfFileEx(static_cast<HANDLE>(file_handle), FILE_MAP_WRITE,
			static_cast<DWORD>(static_cast<u64>(file_offset) >> 32), static_cast<DWORD>(file_offset), map_size, map_base);
	}
	else
	{
		mapped = VirtualAlloc(map_base, map_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	}

	if (mapped != map_base)
	{
		const DWORD err = GetLastError();
		if (mapped)
		{
			if (file_handle)
				UnmapViewOfFile(mapped);
			else
				VirtualFree(mapped, 0, MEM_RELEASE);
		}

		// Put the free range back the way it was.
		ReserveLegacyRange(OffsetPointer(free_start), free_end - free_start);
		Console.Error("(SharedMemoryMappingArea) %s() at %p failed: %u", file_handle ? "MapViewOfFileEx" : "VirtualAlloc", map_base, err);
		return nullptr;
	}

	m_placeholder_ranges.erase(phit);
	if (map_offset != free_start)
	{
		ReserveLegacyRange(OffsetPointer(free_start), map_offset - free_start);
		m_placeholder_ranges.emplace(free_start, map_offset);
	}
	if ((map_offset + map_size) != free_end)
	{
		ReserveLegacyRange(OffsetPointer(map_offset + map_size), free_end - (map_offset + map_size));
		m_placeholder_ranges.emplace(map_offset + map_size, free_end);
	}

	const DWORD prot = ConvertToWinApi(mode);
	if (prot != PAGE_READWRITE)
	{
		DWORD old_prot;
		if (!VirtualProtect(map_base, map_size, prot, &old_prot))
			pxFail("Failed to protect memory mapping");
	}

	m_num_mappings++;
	return static_cast<u8*>(map_base);
}

bool SharedMemoryMappingArea::UnmapLegacy(void* map_base, size_t map_size, bool is_file)
{
	const size_t map_offset = static_cast<u8*>(map_base) - m_base_ptr;

	if (is_file ? !UnmapViewOfFile(map_base) : !VirtualFree(map_base, 0, MEM_RELEASE))
	{
		Console.Error("(SharedMemoryMappingArea) %s() failed: %u", is_file ? "UnmapViewOfFile" : "VirtualFree", GetLastError());
		return false;
	}

	// Merge with the free ranges directly to the left and right: release their reservations and
	// reserve the union as one range, so the area ends up as a single reservation again.
	size_t free_start = map_offset;
	size_t free_end = map_offset + map_size;

	if (free_start > 0)
	{
		PlaceholderMap::iterator left_it = FindPlaceholder(free_start - 1);
		if (left_it != m_placeholder_ranges.end() && left_it->second == free_start)
		{
			VirtualFree(OffsetPointer(left_it->first), 0, MEM_RELEASE);
			free_start = left_it->first;
			m_placeholder_ranges.erase(left_it);
		}
	}

	if (free_end < m_size)
	{
		PlaceholderMap::iterator right_it = FindPlaceholder(free_end);
		if (right_it != m_placeholder_ranges.end() && right_it->first == free_end)
		{
			VirtualFree(OffsetPointer(right_it->first), 0, MEM_RELEASE);
			free_end = right_it->second;
			m_placeholder_ranges.erase(right_it);
		}
	}

	ReserveLegacyRange(OffsetPointer(free_start), free_end - free_start);
	m_placeholder_ranges.emplace(free_start, free_end);

	m_num_mappings--;
	return true;
}

namespace PageFaultHandler
{
	static LONG ExceptionHandler(PEXCEPTION_POINTERS exi);

	static std::recursive_mutex s_exception_handler_mutex;
	static bool s_in_exception_handler = false;
	static bool s_installed = false;
} // namespace PageFaultHandler

LONG PageFaultHandler::ExceptionHandler(PEXCEPTION_POINTERS exi)
{
	// Executing the handler concurrently from multiple threads wouldn't go down well.
	std::unique_lock lock(s_exception_handler_mutex);

	// Prevent recursive exception filtering.
	if (s_in_exception_handler)
		return EXCEPTION_CONTINUE_SEARCH;

	// Only interested in page faults.
	if (exi->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
		return EXCEPTION_CONTINUE_SEARCH;

#if defined(ARCH_X86)
	void* const exception_pc = reinterpret_cast<void*>(exi->ContextRecord->Rip);
#elif defined(ARCH_ARM64)
	void* const exception_pc = reinterpret_cast<void*>(exi->ContextRecord->Pc);
#else
	void* const exception_pc = nullptr;
#endif

	void* const exception_address = reinterpret_cast<void*>(exi->ExceptionRecord->ExceptionInformation[1]);
	const bool is_write = exi->ExceptionRecord->ExceptionInformation[0] == 1;

	s_in_exception_handler = true;

	const HandlerResult handled = HandlePageFault(exception_pc, exception_address, is_write);

	s_in_exception_handler = false;

	return (handled == HandlerResult::ContinueExecution) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

bool PageFaultHandler::Install(Error* error)
{
	std::unique_lock lock(s_exception_handler_mutex);
	pxAssertRel(!s_installed, "Page fault handler has already been installed.");

	PVOID handle = AddVectoredExceptionHandler(1, ExceptionHandler);
	if (!handle)
	{
		Error::SetWin32(error, "AddVectoredExceptionHandler() failed: ", GetLastError());
		return false;
	}

	s_installed = true;
	return true;
}

bool PageFaultHandler::InstallSecondaryThread() { return true; }

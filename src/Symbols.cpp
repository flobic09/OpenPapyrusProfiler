/*
 * Open Papyrus Profiler
 * Copyright (c) 2026 CageTV
 *
 * Released under the Apache License, version 2.0; see LICENSE.
 */
#include "PCH.h"
#include "Symbols.h"

#include <dbghelp.h>

namespace Symbols
{
	namespace
	{
		// DbgHelp keeps one global state per process handle. Another plugin (a crash logger, say) may already use the real process
		// handle, so this tool uses its own made-up handle value, which DbgHelp accepts.
		const HANDLE kProc = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(0x4F505046));

		struct Hit
		{
			std::string   name;
			std::uint64_t address;
			std::uint32_t size;
		};

		BOOL CALLBACK EnumCb(PSYMBOL_INFO a_sym, ULONG, PVOID a_ctx)
		{
			static_cast<std::vector<Hit>*>(a_ctx)->push_back({ std::string(a_sym->Name, a_sym->NameLen), a_sym->Address, a_sym->Size });
			return TRUE;
		}

		// Plain memory only: __try cannot sit in a function that has objects with destructors
		bool SafeRead(std::uint64_t a_addr, std::uint8_t* a_out, std::size_t a_count)
		{
			__try {
				std::memcpy(a_out, reinterpret_cast<const void*>(a_addr), a_count);
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}
	}

	std::optional<std::map<std::string, Found>> ResolveFunctions(const std::vector<std::string>& a_names, std::string& a_error)
	{
		HMODULE mod = nullptr;
		if (REL::Module::IsVR()) {
			mod= GetModuleHandleW(L"OpenPapyrusVR.dll");
			if (!mod) {
				a_error = "OpenPapyrusVR.dll is not loaded";
				return std::nullopt;
			}
		} else {
			mod = GetModuleHandleW(L"OpenPapyrus.dll");
			if (!mod) {
				a_error = "OpenPapyrus.dll is not loaded";
				return std::nullopt;
			}
		}
		wchar_t path[MAX_PATH]{};
		GetModuleFileNameW(mod, path, MAX_PATH);
		const std::filesystem::path dll(path);
		std::error_code             ec;
		if (!std::filesystem::exists(std::filesystem::path(dll).replace_extension(".pdb"), ec)) {
			a_error = "OpenPapyrus.pdb is not next to OpenPapyrus.dll (the profiler finds the engine's functions through it)";
			return std::nullopt;
		}
		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<const std::uint8_t*>(mod) + dos->e_lfanew);
		const DWORD imageSize = nt->OptionalHeader.SizeOfImage;

		SymSetOptions(SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
		const auto dir = dll.parent_path().wstring();
		if (!SymInitializeW(kProc, dir.c_str(), FALSE)) {
			a_error = std::format("SymInitialize failed ({})", GetLastError());
			return std::nullopt;
		}
		const auto base = SymLoadModuleExW(kProc, nullptr, dll.c_str(), L"OpenPapyrus", reinterpret_cast<DWORD64>(mod), imageSize, nullptr, 0);
		if (!base) {
			a_error = std::format("SymLoadModuleEx failed ({})", GetLastError());
			SymCleanup(kProc);
			return std::nullopt;
		}

		std::optional<std::map<std::string, Found>> result;
		IMAGEHLP_MODULEW64   info{};
		info.SizeOfStruct = sizeof(info);
		if (!SymGetModuleInfoW64(kProc, base, &info) || info.SymType != SymPdb) {
			a_error = "the symbols did not load from the PDB";
		} else if (info.PdbUnmatched) {
			a_error = "OpenPapyrus.pdb does not match OpenPapyrus.dll (a different build)";
		} else {
			std::map<std::string, Found> found;
			for (const auto& name : a_names) {
				// the last two name parts are enough to narrow the search; the match itself is exact
				const auto       cut = name.rfind("::", name.rfind("::") - 1);
				const std::string mask = "*" + (cut == std::string::npos ? name : name.substr(cut)) + "*";
				std::vector<Hit> hits;
				SymEnumSymbols(kProc, base, mask.c_str(), EnumCb, &hits);
				for (const auto& h : hits) {
					std::uint8_t first[16]{};
					if (h.name == name && h.size >= 64 && h.address >= base && h.address < base + imageSize && SafeRead(h.address, first, sizeof(first))) {
						found[name] = Found{ static_cast<std::uintptr_t>(h.address), h.size, dll.string() };
						break;
					}
				}
			}
			result = std::move(found);
		}
		SymUnloadModule64(kProc, base);
		SymCleanup(kProc);
		return result;
	}
}

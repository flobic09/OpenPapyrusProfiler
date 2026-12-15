/*
 * Open Papyrus Profiler
 * Copyright (c) 2026 CageTV
 *
 * Released under the Apache License, version 2.0; see LICENSE.
 */
#pragma once

// Finds functions inside OpenPapyrus.dll by name, through the OpenPapyrus.pdb that ships next to it. Nothing is hooked here.
namespace Symbols
{
	struct Found
	{
		std::uintptr_t address{ 0 };  // absolute address of Engine::BSScript::Internal::CodeTasklet::Process
		std::uint32_t  size{ 0 };
		std::string    modulePath;
	};

	// Looks up each exact name. Names the PDB does not have are simply absent from the result. Returns nothing (and says why in a_error) when
	// Open Papyrus or its PDB is missing, or the PDB does not match the DLL.
	std::optional<std::map<std::string, Found>> ResolveFunctions(const std::vector<std::string>& a_names, std::string& a_error);
}

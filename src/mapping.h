// Default button mappings, identical to the tables in the official Settings_b.dll.
#pragma once
#include "settings.h"

// 24 keyboard rules used by a fresh settings.dat.
const HidRule* DefaultKeyRules();

// The official "default" for a controller: the generic table, replaced by the first preset
// whose name fragment occurs (case-sensitively) in the device's product name.
void DefaultPadRules(const std::wstring& productName, HidRule out[24]);

// True when a rule table carries no information (all zero, as left by a fresh settings.dat).
bool RulesBlank(const HidRule r[24]);

std::wstring RulesToHex(const HidRule r[24]);
bool RulesFromHex(const std::wstring& hex, HidRule out[24]);

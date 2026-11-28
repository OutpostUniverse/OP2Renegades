// Version.h - the version of the C++ Renegades missions, the one place it's set.
//
// The Renegades release the C++ missions go with (the loader and Renegades.dll share it). It is in
// each mission's log (its first line) and in each DLL's version resource (mission.rc, built by build.py), so a log or
// a DLL says which release it is. Not in the mission's name: that stays "(C++ Remake)".
//
// Plain #defines only: mission.rc includes this file too, and the resource compiler takes no C++.
#pragma once

#define REN_VERSION_MAJOR 1
#define REN_VERSION_MINOR 2
#define REN_VERSION_PATCH 25

/// "1.2.25": for the log and the resource's version strings.
#define REN_VERSION "1.2.25"

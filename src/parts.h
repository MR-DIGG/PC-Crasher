#pragma once
#include <functional>
#include <string>
// Runs one named piece of Chrome's startup. `log` must reach the disk before it
// returns, so the last line survives a sudden power-off.
using Log = std::function<void(const std::string&)>;
void RunPart(const std::string& name, const Log& log);
bool RunsInBackground(const std::string& name);
int ChildMain();            // body of the helper processes started by "processes"
std::wstring FindChrome();  // empty when Chrome is not installed

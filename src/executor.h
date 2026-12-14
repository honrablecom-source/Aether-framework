#pragma once
#include <string>
#include <cstdint>

bool ExecLua(uint16_t port, const std::string& lua, std::string& error);
bool ProbePort(uint16_t port);

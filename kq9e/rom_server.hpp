#pragma once
#include <string>
namespace kq9e {
// Starts the LAN ROM upload server and log download endpoint.
bool rom_server_start(const std::string& base_dir, int port = 8099);
void rom_server_stop();
std::string rom_server_url();
}
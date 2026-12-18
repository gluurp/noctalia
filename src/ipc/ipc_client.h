#pragma once

#include <string>

class IpcClient {
public:
  // Sends `command` to the running noctalia instance.
  // Prints the response to stdout. Returns 0 on success, 1 on error.
  static int send(const std::string& command);
  // True when a socket exists at the resolved path and accepts a connection.
  static bool reachable();
};

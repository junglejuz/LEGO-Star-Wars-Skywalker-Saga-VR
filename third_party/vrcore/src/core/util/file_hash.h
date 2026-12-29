#pragma once
#include <string>
namespace bvr::util { std::string HashFile(const std::wstring& path); }  // hex SHA-256, empty on failure

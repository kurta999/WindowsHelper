#pragma once

// The dependency-free half of the old monolithic precompiled header:
// standard library, boost, platform C headers and third-party C libraries.
// It must never grow a wxWidgets, GUI or application-service include - that is
// what kept every service in this project bound to the GUI target.

#include <boost/asio.hpp>

#ifdef _WIN32
#include <urlmon.h>
#endif



#include <boost/algorithm/string.hpp>
#include <boost/archive/iterators/binary_from_base64.hpp>
#include <boost/archive/iterators/base64_from_binary.hpp>
#include <boost/archive/iterators/transform_width.hpp>
#include <boost/algorithm/string_regex.hpp>
#include <boost/algorithm/hex.hpp>
#include <boost/crc.hpp>
#include <boost/lexical_cast.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <boost/property_tree/ini_parser.hpp>
#include <boost/program_options.hpp>
#include <boost/tokenizer.hpp>
#include <boost/foreach.hpp>
#include <boost/optional.hpp>
#include <boost/range/adaptor/reversed.hpp>
#include <boost/endian.hpp>
#include <boost/circular_buffer.hpp>
#include <boost/multiprecision/cpp_int.hpp>
#include <boost/date_time/gregorian/gregorian.hpp>

#include <assert.h>

#ifdef _WIN32
#include <shellapi.h>
#include <shlobj.h>
#include <exdisp.h>
#include <shlwapi.h>
#include <powrprof.h>
#include <tlhelp32.h>
#include "Wtsapi32.h"
#include <wlanapi.h>
#endif

#include <any>
#include <iostream>
#include <fstream>
#include <array>
#include <variant>
#include <string>
#include <bitset>
#include <memory>
#include <chrono>
#include <iomanip>
#include <filesystem>
#include <unordered_set>
#include <unordered_map>

#include <algorithm>
#include <bit>
#include <ranges>
#include <future> 
#include <tuple>
#include <set>
#include <thread>
#include <codecvt>
#include <iterator>
#include <queue>
#include <deque>
#include <cstdint>
#include <stack>
#include <stack>
#include <regex>

#ifdef _WIN32
#include <enumser/enumser.h>
#endif
#include <lodepng.h>

#include "utils/AsyncSerial.hpp"

#ifdef USE_OPENCV
#include <opencv4/opencv2/opencv.hpp>
#endif

extern "C"
{
	#include "sha256/sha256.h"
#ifdef USE_BSEC
	#include "bsec/bsec_interface.h"
#endif
	#include <bitfield/bitfield.h>
	#include <isotp/isotp.h>
}

#ifdef _WIN32
#include <Windows.h>
#endif

using namespace std::chrono_literals;

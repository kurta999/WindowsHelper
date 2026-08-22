#pragma once

#include <filesystem>
#include <optional>

#include <boost/property_tree/ptree_fwd.hpp>

// !\brief Reading and writing this project's XML configuration files.
//
// Six loaders used to open the same way - construct a ptree, call read_xml,
// catch std::exception, log "Exception thrown: {}", set a bool - and write the
// same way, each repeating the writer settings that decide what the files look
// like on disk. That was sixteen copies of the same eight lines, and the one
// that mattered most (the indent character and depth) had to agree in eight
// places for the files to stay diff-able.
//
// This is the file half only. What the tree means is each loader's own job.
namespace utils::xml
{
using Tree = boost::property_tree::ptree;

// !\brief Parse an XML file.
// !\return The document, or nothing when the file cannot be read or is not
//          well-formed. Both cases are logged; the caller decides what a
//          missing configuration file means for it.
[[nodiscard]] std::optional<Tree> Load(const std::filesystem::path& path);

// !\brief Write an XML file in this project's format: tab-indented, one level
//         per depth, so the configuration files stay readable in a diff.
// !\return false, having logged, when the file could not be written.
[[nodiscard]] bool Save(const std::filesystem::path& path, const Tree& tree);
}

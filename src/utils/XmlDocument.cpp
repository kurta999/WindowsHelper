#include "pch_core.hpp"

#include "utils/XmlDocument.hpp"

#include "Logger.hpp"

#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>

namespace utils::xml
{
std::optional<Tree> Load(const std::filesystem::path& path)
{
    Tree tree;
    try
    {
        boost::property_tree::read_xml(path.generic_string(), tree);
    }
    catch(const boost::property_tree::xml_parser_error& e)
    {
        /* xml_parser_error carries the file and line; std::exception::what()
           alone does not, and "Exception thrown" with no file name was the
           least useful log line in the project. */
        LOG(LogLevel::Error, "Could not read XML file {}: {} (line {})",
            e.filename(), e.message(), e.line());
        return std::nullopt;
    }
    catch(const std::exception& e)
    {
        LOG(LogLevel::Error, "Could not read XML file {}: {}", path.generic_string(), e.what());
        return std::nullopt;
    }
    return tree;
}

bool Save(const std::filesystem::path& path, const Tree& tree)
{
    try
    {
        boost::property_tree::write_xml(path.generic_string(), tree, std::locale(),
            boost::property_tree::xml_writer_make_settings<Tree::key_type>('\t', 1));
    }
    catch(const std::exception& e)
    {
        LOG(LogLevel::Error, "Could not write XML file {}: {}", path.generic_string(), e.what());
        return false;
    }
    return true;
}
}

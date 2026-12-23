#include "CrealityMaterials.hpp"

#include <map>
#include <optional>
#include <mutex>
#include <exception>

#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>
#include <nlohmann/json.hpp>

#include "libslic3r/Utils.hpp"

namespace Slic3r {

namespace {

using MaterialTable = std::map<std::string, CrealityMaterial>;

// Read once per process. A missing or unreadable file is not kept, so a later call, after
// resources_dir() is set, reads it again.
const MaterialTable* material_table()
{
    static std::mutex                   mutex;
    static std::optional<MaterialTable> table;
    std::lock_guard<std::mutex>         lock(mutex);
    if (table)
        return &*table;

    const std::string path = resources_dir() + "/printers/creality_materials.json";
    try {
        boost::nowide::ifstream file(path);
        if (!file.is_open()) {
            BOOST_LOG_TRIVIAL(warning) << "Creality material table not found: " << path;
            return nullptr;
        }
        nlohmann::json doc;
        file >> doc;
        MaterialTable read;
        for (const auto& [code, row] : doc.at("materials").items())
            read.emplace(code, CrealityMaterial{row.value("name", ""), row.value("type", ""), row.value("vendor", "")});
        table = std::move(read);
        return &*table;
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Creality material table unreadable: " << e.what();
        return nullptr;
    }
}

} // namespace

std::optional<CrealityMaterial> find_creality_material(const std::string& code)
{
    if (code.empty())
        return std::nullopt;
    const MaterialTable* table = material_table();
    if (table == nullptr)
        return std::nullopt;
    auto it = table->find(code);
    if (it == table->end() && code.size() == 6 && code.front() == '0')
        it = table->find(code.substr(1));
    if (it == table->end())
        return std::nullopt;
    return it->second;
}

} // namespace Slic3r

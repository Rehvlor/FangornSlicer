#pragma once

#include <optional>
#include <string>

namespace Slic3r {

// A Creality material, as Creality Print names the product behind a material code.
struct CrealityMaterial
{
    std::string name;   // "CR-ABS", "Hyper PLA", "eSUN TPU-95A"
    std::string type;   // "ABS", "PLA", "TPU"
    std::string vendor; // "Creality", "Generic", "eSUN"
};

// The material a code stands for. A CFS slot reports the code of its RFID tag in its "rfid"
// field ("07001"); the Hi's CFS reports the same code with a leading zero ("007001"). The table
// is resources/printers/creality_materials.json, taken from Creality Print's profiles.
std::optional<CrealityMaterial> find_creality_material(const std::string& code);

} // namespace Slic3r

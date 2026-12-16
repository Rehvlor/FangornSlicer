#pragma once

#include <nlohmann/json_fwd.hpp>

namespace Slic3r { namespace GUI {

// The texts of the page in resources/web/parametrics, translated, by the key its T() calls use.
// "Variable name" ones become names in formulas: lower case, and best kept to one word.
nlohmann::json parametric_page_strings();

}} // namespace Slic3r::GUI

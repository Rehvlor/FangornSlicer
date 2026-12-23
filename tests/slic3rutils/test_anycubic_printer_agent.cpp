#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "slic3r/Utils/AnycubicPrinterAgent.hpp"
#include "slic3r/Utils/NetworkAgentFactory.hpp"

#include <string>
#include <vector>

using namespace Slic3r;

namespace {

// A filament_hub status as the Anycubic firmware reports it: two ACE units of four slots, colours as [r, g, b].
nlohmann::json two_aces()
{
    return nlohmann::json::parse(R"({
        "filament_hub": {
            "filament_hubs": [
                { "id": 0, "slots": [
                    { "index": 0, "status": "ready", "type": "PLA", "color": [255, 0, 0], "sku": "AHPLRD-101", "source": 1 },
                    { "index": 1, "status": "empty", "type": "", "color": [0, 0, 0], "source": 3 },
                    { "index": 2, "status": "ready", "type": "PETG", "color": [0, 128, 255], "source": 2 },
                    { "index": 3, "status": "runout", "type": "PLA", "color": [10, 10, 10], "source": 2 } ] },
                { "id": 1, "slots": [
                    { "index": 0, "status": "empty", "type": "", "color": [0, 0, 0], "source": 3 },
                    { "index": 1, "status": "ready", "type": "TPU", "color": [255, 255, 255], "source": 1 } ] }
            ]
        }
    })");
}

} // namespace

TEST_CASE("The Anycubic agent reads loaded ACE slots, four per unit", "[AnycubicPrinterAgent]")
{
    std::vector<AnycubicPrinterAgent::AmsTrayData> trays;
    int                                            max_slot_index = -1;
    REQUIRE(AnycubicPrinterAgent::parse_filament_hub(two_aces(), trays, max_slot_index));

    // Empty and run out slots hold nothing; the second unit's slot 1 is slot 5 overall.
    REQUIRE(trays.size() == 3);
    CHECK(trays[0].slot_index == 0);
    CHECK(trays[0].tray_type == "PLA");
    CHECK(trays[0].tray_color == "FF0000FF");
    CHECK(trays[1].slot_index == 2);
    CHECK(trays[1].tray_color == "0080FFFF");
    CHECK(trays[2].slot_index == 5);
    CHECK(trays[2].tray_type == "TPU");
    for (const auto &tray : trays)
        CHECK(tray.has_filament);
    // The second unit reported two slots but has four: slots 0 to 7.
    CHECK(max_slot_index == 7);
}

TEST_CASE("The Anycubic agent finds no ACE in a status without filament_hub", "[AnycubicPrinterAgent]")
{
    std::vector<AnycubicPrinterAgent::AmsTrayData> trays;
    int                                            max_slot_index = 0;
    CHECK_FALSE(AnycubicPrinterAgent::parse_filament_hub(nlohmann::json::object(), trays, max_slot_index));
    CHECK_FALSE(AnycubicPrinterAgent::parse_filament_hub(nlohmann::json::parse(R"({ "filament_hub": { "filament_hubs": [] } })"),
                                                         trays, max_slot_index));
    CHECK(trays.empty());
}

TEST_CASE("The Anycubic agent is registered and connects without an API key", "[AnycubicPrinterAgent]")
{
    // Registering twice keeps one entry per id.
    NetworkAgentFactory::register_all_agents();
    const PrinterAgentInfo *info = NetworkAgentFactory::get_printer_agent_info(ANYCUBIC_PRINTER_AGENT_ID);
    REQUIRE(info != nullptr);
    CHECK(info->display_name == "Anycubic (Rinkhals)");
    CHECK(is_keyless_moonraker_agent(ANYCUBIC_PRINTER_AGENT_ID));
    CHECK(is_keyless_moonraker_agent(MOONRAKER_PRINTER_AGENT_ID));
    CHECK_FALSE(is_keyless_moonraker_agent(QIDI_PRINTER_AGENT_ID));
}

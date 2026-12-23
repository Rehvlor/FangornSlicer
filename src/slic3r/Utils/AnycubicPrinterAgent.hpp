#pragma once

#include "IPrinterAgent.hpp"
#include "MoonrakerPrinterAgent.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace Slic3r {

// Anycubic printers running the community firmware Rinkhals, which adds Moonraker (port 7125) to the
// stock firmware. Everything goes through Moonraker; this agent adds Moonraker's port when only an address
// is given, and reads the ACE filament units from the firmware's filament_hub object, falling back to the
// Happy Hare status Rinkhals also publishes. Printers on the stock firmware have no Moonraker to talk to.
class AnycubicPrinterAgent final : public MoonrakerPrinterAgent
{
public:
    explicit AnycubicPrinterAgent(std::string log_dir);
    ~AnycubicPrinterAgent() override = default;

    // Public so the tests can check the trays parse_filament_hub() returns.
    using MoonrakerPrinterAgent::AmsTrayData;

    static AgentInfo get_agent_info_static();
    AgentInfo        get_agent_info() override { return get_agent_info_static(); }

    bool fetch_filament_info(std::string dev_id, FilamentSyncMode sync_mode = FilamentSyncMode::pull) override;

    // Turn the `result.status` object of a filament_hub query into one tray per loaded ACE slot, four slots per
    // unit, and the highest slot index of all units. Returns false when the status has no filament_hub units.
    static bool parse_filament_hub(const nlohmann::json& status, std::vector<AmsTrayData>& trays, int& max_slot_index);

protected:
    bool init_device_info(const std::string& dev_id, const std::string& dev_ip, const std::string& username,
                          const std::string& password, bool use_ssl, const std::string& port) override;
    std::string ams_unit_name(int ams_id) const override;
};

} // namespace Slic3r

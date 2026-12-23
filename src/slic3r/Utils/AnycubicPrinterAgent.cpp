#include "AnycubicPrinterAgent.hpp"

#include "Http.hpp"
#include "NetworkAgentFactory.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "slic3r/GUI/GUI_App.hpp"

#include <boost/log/trivial.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>

namespace Slic3r {

namespace {

constexpr int  SLOTS_PER_ACE  = 4;
constexpr char MOONRAKER_PORT[] = "7125";

// An ACE slot's colour, an [r, g, b] list, as RRGGBBAA.
std::string slot_color(const nlohmann::json& color)
{
    if (color.is_string())
        return color.get<std::string>();
    if (!color.is_array() || color.size() < 3)
        return {};
    int rgb[3];
    for (int i = 0; i < 3; ++i) {
        if (!color[i].is_number())
            return {};
        rgb[i] = std::clamp(color[i].get<int>(), 0, 255);
    }
    char hex[9];
    std::snprintf(hex, sizeof(hex), "%02X%02X%02XFF", rgb[0], rgb[1], rgb[2]);
    return hex;
}

} // namespace

const std::string AnycubicPrinterAgent_VERSION = "0.0.1";

AnycubicPrinterAgent::AnycubicPrinterAgent(std::string log_dir) : MoonrakerPrinterAgent(std::move(log_dir)) {}

AgentInfo AnycubicPrinterAgent::get_agent_info_static()
{
    return AgentInfo{ANYCUBIC_PRINTER_AGENT_ID, "Anycubic (Rinkhals)", AnycubicPrinterAgent_VERSION,
                     "Anycubic printers with the Rinkhals firmware, through Moonraker"};
}

bool AnycubicPrinterAgent::init_device_info(const std::string& dev_id, const std::string& dev_ip, const std::string& username,
                                            const std::string& password, bool use_ssl, const std::string& port)
{
    // Rinkhals serves Mainsail or Fluidd on port 80 and Moonraker on its own port.
    return MoonrakerPrinterAgent::init_device_info(dev_id, dev_ip, username, password, use_ssl, port.empty() ? MOONRAKER_PORT : port);
}

std::string AnycubicPrinterAgent::ams_unit_name(int ams_id) const { return "ACE " + std::to_string(ams_id + 1); }

bool AnycubicPrinterAgent::parse_filament_hub(const nlohmann::json& status, std::vector<AmsTrayData>& trays, int& max_slot_index)
{
    trays.clear();
    max_slot_index = -1;
    if (!status.is_object() || !status.contains("filament_hub") || !status["filament_hub"].is_object())
        return false;
    const nlohmann::json& hubs = status["filament_hub"].value("filament_hubs", nlohmann::json::array());
    if (!hubs.is_array() || hubs.empty())
        return false;

    for (size_t unit = 0; unit < hubs.size(); ++unit) {
        const nlohmann::json& hub = hubs[unit];
        if (!hub.is_object() || !hub.contains("slots") || !hub["slots"].is_array())
            continue;
        const nlohmann::json& slots = hub["slots"];
        for (size_t i = 0; i < slots.size(); ++i) {
            const nlohmann::json& slot  = slots[i];
            if (!slot.is_object())
                continue;
            const int local = slot.contains("index") && slot["index"].is_number_integer() ? slot["index"].get<int>() : int(i);
            if (local < 0 || local >= SLOTS_PER_ACE)
                continue;
            const int index = int(unit) * SLOTS_PER_ACE + local;
            max_slot_index  = std::max(max_slot_index, index);

            // "ready" holds filament; "empty" and "runout" do not. Other states pass while the slot feeds.
            const std::string state    = safe_json_string(slot, "status");
            const std::string material = safe_json_string(slot, "type");
            if (material.empty() || state == "empty" || state == "runout")
                continue;
            AmsTrayData tray;
            tray.slot_index   = index;
            tray.has_filament = true;
            tray.tray_type    = material;
            tray.tray_color   = slot.contains("color") ? slot_color(slot["color"]) : std::string();
            trays.push_back(std::move(tray));
        }
    }
    if (max_slot_index < 0)
        return false;
    // Whole units: a unit with fewer slots reported still has four.
    max_slot_index = (max_slot_index / SLOTS_PER_ACE + 1) * SLOTS_PER_ACE - 1;
    return true;
}

bool AnycubicPrinterAgent::fetch_filament_info(std::string dev_id, FilamentSyncMode sync_mode)
{
    std::string response_body;
    std::string http_error;
    auto        http = Http::get(join_url(device_info.base_url, "/printer/objects/query?filament_hub"));
    if (!device_info.api_key.empty())
        http.header("X-Api-Key", device_info.api_key);
    http.timeout_connect(5)
        .timeout_max(10)
        .on_complete([&](std::string body, unsigned status) {
            if (status == 200)
                response_body = std::move(body);
            else
                http_error = "HTTP error: " + std::to_string(status);
        })
        .on_error([&](std::string, std::string err, unsigned) { http_error = std::move(err); })
        .perform_sync();

    std::vector<AmsTrayData> trays;
    int                      max_slot_index = -1;
    const nlohmann::json     json           = nlohmann::json::parse(response_body, nullptr, false, true);
    if (!json.is_discarded() && json.contains("result") && json["result"].contains("status") &&
        parse_filament_hub(json["result"]["status"], trays, max_slot_index)) {
        auto* bundle = GUI::wxGetApp().preset_bundle;
        for (AmsTrayData& tray : trays) {
            tray.tray_info_idx = bundle ? bundle->filaments.filament_id_by_type(tray.tray_type) : std::string();
            if (tray.tray_info_idx.empty())
                tray.tray_info_idx = map_filament_type_to_generic_id(tray.tray_type);
        }
        BOOST_LOG_TRIVIAL(info) << "AnycubicPrinterAgent::fetch_filament_info: " << trays.size() << " loaded ACE slots of "
                                << (max_slot_index + 1);
        build_ams_payload((max_slot_index + 1) / SLOTS_PER_ACE, max_slot_index, trays);
        return true;
    }
    BOOST_LOG_TRIVIAL(info) << "AnycubicPrinterAgent::fetch_filament_info: no filament_hub (" << http_error
                            << "), trying the Moonraker filament systems";
    return MoonrakerPrinterAgent::fetch_filament_info(std::move(dev_id), sync_mode);
}

} // namespace Slic3r

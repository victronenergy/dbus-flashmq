#ifndef GUICUSTOMIZATIONS_H
#define GUICUSTOMIZATIONS_H

#include <string>
#include <vector>
#include <unordered_map>
#include <filesystem>
#include "types.h"

namespace dbus_flashmq
{

// The roots of the extension manager's collections: apps in <root>/GxApps/<ID>, the partner pack in <root>/GxPartnerPack/<ID>.
constexpr std::string_view gx_apps_root("/run/venus-extension-manager/");
constexpr std::string_view gx_partner_pack_root("/data/conf/");

struct GuiCustomizationChunk
{
    std::string blob_file_path;
    uintmax_t full_file_size {};
    uintmax_t offset {};
    uintmax_t size {};

    std::string get_base64() const;
};

struct GuiCustomizationEntry
{
    const std::string m_app_basename;
    const std::string m_blob_file_path;
    const std::string m_sha256_hex {};
    const std::vector<GuiCustomizationChunk> m_chunks;

    static std::filesystem::path get_blob_file_path(const std::filesystem::path &dir, std::string app_basename);
    static std::vector<GuiCustomizationChunk> calculate_chunks(const std::filesystem::path &blob_file_path);

public:
    GuiCustomizationEntry(const std::string &name, const std::filesystem::path &dir_path);


};

/**
 * @brief The GuiCustomizations class is an interface for loading GUIv2 customizations
 *
 * As an example, see:
 *
 * https://github.com/victronenergy/gui-v2/tree/main/examples/DeviceList
 *
 * It publishes:
 *
 * N/<portalid>/GuiCustomizations/Applist
 *     ["DeviceListExample"]
 * N/<portalid>/GuiCustomizations/Apps/DeviceListExample/info
 *     {
 *         "chunk_count": 2,
 *         "fetch_prefix": "R/<portalid>/GuiCustomizations/Apps/DeviceListExample/Chunks/",
 *         "sha256": "a3de5fdc0975d3d28fec938a3513d4a241b149d5539be354b45f22a29a800909"
 *     }
 *
 *
 * Publishing to the fetch prefix with a chunk numer, like:
 *
 * R/<portalid>/GuiCustomizations/DeviceListExample/Apps/Chunks/0
 *
 * will cause the GX to publish:
 *
 * N/<portalid>/GuiCustomizations/DeviceListExample/Apps/Chunks/0
 *     {"base64":"dV9Ig....p9Cg=="}
 *
 * The plugins are those of the apps and partner pack com.victronenergy.extensionmanager has enabled (/GxApps/<ID>/Enable or
 * /GxPartnerPack/<ID>/Enable is 1). Each lists its plugins in /GxApps/<ID>/GuiV2Plugins or
 * /GxPartnerPack/<ID>/GuiV2Plugins, named "<ID>.<NAME>", and the extension manager installs each one as
 * /run/venus-extension-manager/GxApps/<ID>/gui-v2/<ID>.<NAME>.json or /data/conf/GxPartnerPack/<ID>/gui-v2/<ID>.<NAME>.json.
 * Published names are these plugin names.
 */
class GuiCustomizations
{
    // An app, as the extension manager's items say.
    struct App
    {
        bool enabled = false;
        std::vector<std::string> plugins;
    };

    std::filesystem::path m_apps_root;
    std::filesystem::path m_partner_pack_root;
    // By folder: "GxApps/<ID>" or "GxPartnerPack/<ID>".
    std::unordered_map<std::string, App> m_apps;
    // The plugins of the enabled apps, by name.
    std::unordered_map<std::string, GuiCustomizationEntry> m_apps_cache;
    static void publish_filtered(
            const std::string *read_request, const std::vector<std::string> *read_request_split, const std::string &topic, const std::string &payload);
    void publish_chunk(const std::string &vrm_id, const std::string &app_name, const unsigned int chunk_no);
public:
    explicit GuiCustomizations(const std::filesystem::path &apps_root = gx_apps_root,
                               const std::filesystem::path &partner_pack_root = gx_partner_pack_root);
    bool update(const Item &item);
    bool clear();
    void publish_customizations(
            const std::string &vrm_id, const std::string *read_request, const std::vector<std::string> *read_request_split);
};



}


#endif // GUICUSTOMIZATIONS_H

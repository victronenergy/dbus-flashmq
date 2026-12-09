#include "guicustomizations.h"

#include <filesystem>
#include <fstream>
#include <algorithm>
#include "vendor/json.hpp"
#include "vendor/flashmq_plugin.h"
#include "utils.h"

dbus_flashmq::GuiCustomizationEntry::GuiCustomizationEntry(const std::string &name, const std::filesystem::path &dir_path) :
    m_app_basename(name),
    m_blob_file_path(get_blob_file_path(dir_path, m_app_basename)),
    m_sha256_hex(dbus_flashmq::hash_file(m_blob_file_path)),
    m_chunks(calculate_chunks(m_blob_file_path))
{

}

std::filesystem::path dbus_flashmq::GuiCustomizationEntry::get_blob_file_path(const std::filesystem::path &dir, std::string app_basename)
{
    app_basename.append(".json");
    std::filesystem::path result(dir / "gui-v2" / app_basename);
    return result;
}

std::vector<dbus_flashmq::GuiCustomizationChunk> dbus_flashmq::GuiCustomizationEntry::calculate_chunks(const std::filesystem::path &blob_file_path)
{
    if (!(std::filesystem::exists(blob_file_path) && std::filesystem::is_regular_file(blob_file_path)))
    {
        std::string err("Can't calculate chuks for ");
        err.append(blob_file_path);
        throw std::runtime_error(err);
    }

    const uintmax_t total_size {std::filesystem::file_size(blob_file_path)};
    uintmax_t pos = 0;

    std::vector<GuiCustomizationChunk> result;

    while (pos < total_size)
    {
        const uintmax_t total_left { total_size - pos };
        const uintmax_t cur_chunk_size { std::min<uintmax_t>(total_left, 4096)};

        auto &x = result.emplace_back();
        x.blob_file_path = blob_file_path;
        x.full_file_size = total_size;
        x.offset = pos;
        x.size = cur_chunk_size;

        pos += cur_chunk_size;
    }

    return result;
}

dbus_flashmq::GuiCustomizations::GuiCustomizations(const std::filesystem::path &apps_root, const std::filesystem::path &partner_pack_root) :
    m_apps_root(apps_root),
    m_partner_pack_root(partner_pack_root)
{
}

/**
 * @brief Record an app's /GxApps/<ID>/Enable or /GxApps/<ID>/GuiV2Plugins, or the same of /GxPartnerPack/<ID>, and load
 * or drop its plugins to match.
 * @return Whether the plugins to publish changed.
 *
 * A plugin whose file can't be read is logged and skipped until its app's items change again: the extension manager
 * sets Enable only once an app's files are installed.
 */
bool dbus_flashmq::GuiCustomizations::update(const Item &item)
{
    // An ItemsChanged entry with only a text or limits isn't a new value.
    if (!item.get_value().value)
        return false;

    const std::string folder = item.get_gx_app_folder();
    const std::filesystem::path dir = (folder.starts_with("GxPartnerPack/") ? m_partner_pack_root : m_apps_root) / folder;
    App &app = m_apps[folder];
    const std::vector<std::string> before = app.enabled ? app.plugins : std::vector<std::string>();

    if (item.is_gx_app_enable())
        app.enabled = item.is_enabled();
    else
        app.plugins = item.get_string_list();

    const std::vector<std::string> after = app.enabled ? app.plugins : std::vector<std::string>();
    bool changed = false;

    for (const std::string &name : before)
    {
        if (std::find(after.begin(), after.end(), name) == after.end())
            changed = m_apps_cache.erase(name) > 0 || changed;
    }

    for (const std::string &name : after)
    {
        if (m_apps_cache.contains(name))
            continue;

        try
        {
            m_apps_cache.try_emplace(name, name, dir);
            changed = true;
        }
        catch (std::exception &ex)
        {
            flashmq_logf(LOG_ERROR, "Error indexing gui-v2 plugin '%s': %s", name.c_str(), ex.what());
        }
    }

    // Removing an app makes its values invalid: nothing left to remember.
    if (!app.enabled && app.plugins.empty())
        m_apps.erase(folder);

    return changed;
}

/**
 * @brief Forget all apps, as when the extension manager goes away.
 * @return Whether the plugins to publish changed.
 */
bool dbus_flashmq::GuiCustomizations::clear()
{
    const bool changed = !m_apps_cache.empty();
    m_apps.clear();
    m_apps_cache.clear();
    return changed;
}

void dbus_flashmq::GuiCustomizations::publish_filtered(
        const std::string *read_request, const std::vector<std::string> *read_request_split, const std::string &topic, const std::string &payload)
{
    assert(!read_request_split || read_request_split->at(0) == "R");

    if (read_request && read_request_split && read_request_split->at(0) == "R")
    {
        std::string r_to_n_transform = *read_request;
        r_to_n_transform.at(0) = 'N';

        if (!topic.starts_with(r_to_n_transform))
            return;
    }

    flashmq_publish_message(topic, 0, false, payload);
}

void dbus_flashmq::GuiCustomizations::publish_chunk(const std::string &vrm_id, const std::string &app_name, const unsigned int chunk_no)
{
    const auto &app = m_apps_cache.at(app_name);

    if (chunk_no >= app.m_chunks.size())
        return;

    const auto &chunk = app.m_chunks.at(chunk_no);

    const std::string b64 = chunk.get_base64();

    std::ostringstream topic_oss;
    topic_oss << "N/" << vrm_id << "/GuiCustomizations/Apps/" << app_name << "/Chunks/" << chunk_no;
    const std::string topic(topic_oss.str());

    nlohmann::json chunk_info = nlohmann::json::object();
    chunk_info["base64"] = b64;

    flashmq_publish_message(topic, 0, false, chunk_info.dump());
}

void dbus_flashmq::GuiCustomizations::publish_customizations(
        const std::string &vrm_id, const std::string *read_request, const std::vector<std::string> *read_request_split)
{
    try
    {
        if (read_request_split && read_request_split->size() == 7 && read_request_split->at(2) == "GuiCustomizations" && read_request_split->at(5) == "Chunks")
        {
            const unsigned int chunkno{value_to_int_ranged<unsigned int>(read_request_split->at(6))};
            publish_chunk(vrm_id, read_request_split->at(4), chunkno);
            return;
        }

        {
            nlohmann::json apps_list = nlohmann::json::array({});

            for (auto &pair : m_apps_cache)
            {
                auto obj = nlohmann::json::object();
                obj["name"] = pair.first;
                obj["sha256"] = pair.second.m_sha256_hex;
                apps_list.push_back(obj);
            }

            std::ostringstream applist_oss;
            applist_oss << "N/" << vrm_id << "/GuiCustomizations/Applist";

            publish_filtered(read_request, read_request_split, applist_oss.str(), apps_list.dump());
        }

        {
            nlohmann::json info = nlohmann::json::object();

            for (auto &pair : m_apps_cache)
            {
                std::ostringstream base_path_oss;
                base_path_oss << "N/" << vrm_id << "/GuiCustomizations/Apps/" << pair.first;
                const std::string base_path(base_path_oss.str());
                std::string fetch_prefix(base_path + "/Chunks/");
                fetch_prefix.at(0) = 'R';

                info["sha256"] = pair.second.m_sha256_hex;
                info["chunk_count"] = pair.second.m_chunks.size();
                info["fetch_prefix"] = fetch_prefix;

                publish_filtered(read_request, read_request_split, base_path + "/info", info.dump());
            }
        }
    }
    catch (std::exception &ex)
    {
        flashmq_logf(LOG_ERROR, "Error in GuiCustomizations::publish_customizations: %s", ex.what());
    }
}

std::string dbus_flashmq::GuiCustomizationChunk::get_base64() const
{
    if (size > 1024*1024*10)
        throw std::runtime_error("get_base64 chunk size error");

    if (std::filesystem::file_size(blob_file_path) != full_file_size)
    {
        throw std::runtime_error("get_base64 chunk size error: file size changed on disk?");
    }

    std::ifstream f;
    f.exceptions(std::ios::badbit);
    f.open(blob_file_path, std::ios::binary);

    std::vector<char> buf(static_cast<size_t>(size));
    f.seekg(static_cast<size_t>(offset));
    f.read(buf.data(), static_cast<std::streamsize>(buf.size()));

    if (static_cast<size_t>(f.gcount()) != buf.size())
    {
        throw std::runtime_error("GuiCustomizationChunk::get_base64 error");
    }

    const auto chunk_view = make_string_view(buf, 0u, buf.size());
    const std::string b64 = base64_encode(chunk_view);
    return b64;
}

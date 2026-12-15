#include <sys/epoll.h>
#include <cstring>
#include <variant>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <unistd.h>

#include "flashmq-dbus-plugin-tests.h"
#include "vendor/flashmq_plugin.h"
#include "testerglobals.h"
#include "utils.h"
#include "state.h"
#include "guicustomizations.h"
#include "dbusutils.h"

#define MAX_EVENTS 25

void tests_init_once()
{
    testCount = 0;
    failCount = 0;
}

using namespace dbus_flashmq;

AuthResult dbus_flashmq::acl_check_helper(
    void *thread_data, const AclAccess access, const std::string &clientid, const std::string &username,
    const std::string &topic, const std::string &payload)
{
    std::vector<std::string> subtopics = splitToVector(topic, '/');
    return flashmq_plugin_acl_check(thread_data, access, clientid, username, topic, subtopics, "", payload, 0, false, {}, {}, nullptr);
}

int integration_permission_tests(void *data)
{
    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "some_client_id", "token/evcharger/HQ2401ABCDE", "I/local/in/evcharger/HQ2401ABCDE/vregset/gx2evcs"),
        AuthResult::success);

    // Normal token users can publish on out paths.
    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "some_client_id", "token/evcharger/HQ2401ABCDE", "I/local/out/evcharger/HQ2401ABCDE/vregset/gx2evcs"),
        AuthResult::acl_denied);


    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "some_client_id", "token/evcharger/QQ2401ABCDE", "I/local/in/evcharger/HQ2401ABCDE/vregset/gx2evcs"),
        AuthResult::acl_denied);

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "some_client_id", "token/evcharger/QQ2401ABCDE", "I/local/out/evcharger/HQ2401ABCDE/vregset/gx2evcs"),
        AuthResult::acl_denied);


    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "some_client_id", "token/evcharger/HQ2401ABCDE", "I/local/in/otherrole/HQ2401ABCDE/vregset/gx2evcs"),
        AuthResult::acl_denied);

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "some_client_id", "token/evcharger/HQ2401ABCDE", "I/local/out/otherrole/HQ2401ABCDE/vregset/gx2evcs"),
        AuthResult::acl_denied);

    return 0;
}

int read_only_vrm_mode_tests(void *data)
{
    State *state = static_cast<State*>(data);
    VrmPortalMode vrm_mode_org = state->vrm_portal_mode;

    state->vrm_portal_mode = VrmPortalMode::Full;

    const std::string vrmid = state->unique_vrm_id;

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "GXdbus_foo", "GXdbus", "W/" + vrmid + "/keepalive/bla/0", "{ \"value\": 0 }"),
        AuthResult::success);

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "GXdbus_foo", "GXdbus", "R/" + vrmid + "/settings/0/Settings/Gui/StartWithMenuView"),
        AuthResult::success);

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "GXdbus_foo", "GXdbus", "P/" + vrmid + "/in"),
        AuthResult::success);

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "GXdbus_foo", "GXdbus", "I/" + vrmid + "/in"),
        AuthResult::success);

    state->vrm_portal_mode = VrmPortalMode::ReadOnly;

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "GXdbus_foo", "GXdbus", "W/" + vrmid + "/x", "{ \"value\": 0 }"),
        AuthResult::acl_denied);

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "GXdbus_foo", "GXdbus", "R/" + vrmid + "/settings/0/Settings/LoadSheddingApi/Token"),
        AuthResult::success);

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "GXdbus_foo", "GXdbus", "P/" + vrmid + "/in"),
        AuthResult::acl_denied);

    FMQ_COMPARE(
        acl_check_helper(data, AclAccess::write, "GXdbus_foo", "GXdbus", "I/" + vrmid + "/in"),
        AuthResult::acl_denied);


    state->vrm_portal_mode = vrm_mode_org;

    return 0;
}


// A value in a test D-Bus message. std::monostate is an invalid value, as velib sends for each path of a branch
// it removes.
using TestDbusValue = std::variant<std::monostate, int, std::vector<std::string>>;

/**
 * @brief Items as a service sends them in ItemsChanged, read by the same function as a real message.
 */
static std::unordered_map<std::string, Item> items_changed(const std::string &service, const std::vector<std::pair<std::string, TestDbusValue>> &values)
{
    DBusMessage *msg = dbus_message_new_signal("/", "com.victronenergy.BusItem", "ItemsChanged");
    DBusMessageIter iter, array;
    dbus_message_iter_init_append(msg, &iter);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sa{sv}}", &array);

    for (const auto &[path, value] : values)
    {
        DBusMessageIter entry, dict, dict_entry, variant, list;
        dbus_message_iter_open_container(&array, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        const char *path_c = path.c_str();
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &path_c);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_ARRAY, "{sv}", &dict);
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &dict_entry);
        const char *key = "Value";
        dbus_message_iter_append_basic(&dict_entry, DBUS_TYPE_STRING, &key);

        if (const int *i = std::get_if<int>(&value))
        {
            const dbus_int32_t v = *i;
            dbus_message_iter_open_container(&dict_entry, DBUS_TYPE_VARIANT, "i", &variant);
            dbus_message_iter_append_basic(&variant, DBUS_TYPE_INT32, &v);
        }
        else if (const std::vector<std::string> *strings = std::get_if<std::vector<std::string>>(&value))
        {
            dbus_message_iter_open_container(&dict_entry, DBUS_TYPE_VARIANT, "as", &variant);
            dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "s", &list);
            for (const std::string &each : *strings)
            {
                const char *v = each.c_str();
                dbus_message_iter_append_basic(&list, DBUS_TYPE_STRING, &v);
            }
            dbus_message_iter_close_container(&variant, &list);
        }
        else
        {
            // velib's invalid value: an empty array of ints.
            dbus_message_iter_open_container(&dict_entry, DBUS_TYPE_VARIANT, "ai", &variant);
            dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "i", &list);
            dbus_message_iter_close_container(&variant, &list);
        }

        dbus_message_iter_close_container(&dict_entry, &variant);
        dbus_message_iter_close_container(&dict, &dict_entry);
        dbus_message_iter_close_container(&entry, &dict);
        dbus_message_iter_close_container(&array, &entry);
    }

    dbus_message_iter_close_container(&iter, &array);

    std::unordered_map<std::string, Item> items = get_from_dict_with_dict_with_text_and_value(msg);
    dbus_message_unref(msg);

    for (auto &[path, item] : items)
        item.set_partial_mapping_details(service);
    return items;
}

int gx_app_item_tests()
{
    using Plugins = std::vector<std::string>;
    auto items = items_changed("com.victronenergy.extensionmanager", {
        {"/GxApps/first/Enable", 1}, {"/GxApps/first/GuiV2Plugins", Plugins{"first.A", "first.B"}},
        {"/GxApps/second/Enable", 0}, {"/GxApps/gone/Enable", std::monostate()}, {"/GxApps/gone/GuiV2Plugins", std::monostate()},
        {"/GxApps/first/Version", 1}, {"/GxApps/a/b/Enable", 1}, {"/CustomBranding", 1}});

    FMQ_COMPARE(items.at("/GxApps/first/Enable").is_gx_app_enable(), true);
    FMQ_COMPARE(items.at("/GxApps/first/Enable").get_gx_app_folder(), "GxApps/first");
    FMQ_COMPARE(items.at("/GxApps/first/Enable").is_enabled(), true);
    FMQ_COMPARE(items.at("/GxApps/second/Enable").is_enabled(), false);
    FMQ_COMPARE(items.at("/GxApps/gone/Enable").is_enabled(), false);

    FMQ_COMPARE(items.at("/GxApps/first/GuiV2Plugins").is_gx_app_gui_plugins(), true);
    FMQ_COMPARE(items.at("/GxApps/first/GuiV2Plugins").get_gx_app_folder(), "GxApps/first");
    FMQ_COMPARE(items.at("/GxApps/first/GuiV2Plugins").get_string_list(), (Plugins{"first.A", "first.B"}));
    FMQ_COMPARE(items.at("/GxApps/gone/GuiV2Plugins").get_string_list(), Plugins{});

    // Other paths, and the same path from another service, aren't the app's.
    for (const std::string path : {"/GxApps/first/Version", "/GxApps/a/b/Enable", "/CustomBranding"})
    {
        FMQ_COMPARE(items.at(path).is_gx_app_enable(), false);
        FMQ_COMPARE(items.at(path).is_gx_app_gui_plugins(), false);
    }
    FMQ_COMPARE(items_changed("com.victronenergy.settings", {{"/GxApps/first/Enable", 1}}).at("/GxApps/first/Enable").is_gx_app_enable(), false);

    // The partner pack's items are recognised the same way, with their own folder.
    auto pack = items_changed("com.victronenergy.extensionmanager", {
        {"/GxPartnerPack/first/Enable", 1}, {"/GxPartnerPack/first/GuiV2Plugins", Plugins{"first.Branding"}},
        {"/GxPartnerPack/a/b/Enable", 1}, {"/GxOther/first/Enable", 1}});
    FMQ_COMPARE(pack.at("/GxPartnerPack/first/Enable").is_gx_app_enable(), true);
    FMQ_COMPARE(pack.at("/GxPartnerPack/first/Enable").get_gx_app_folder(), "GxPartnerPack/first");
    FMQ_COMPARE(pack.at("/GxPartnerPack/first/GuiV2Plugins").is_gx_app_gui_plugins(), true);
    FMQ_COMPARE(pack.at("/GxPartnerPack/a/b/Enable").is_gx_app_enable(), false);
    FMQ_COMPARE(pack.at("/GxOther/first/Enable").is_gx_app_enable(), false);

    return 0;
}

/**
 * @brief Points State at a fresh apps folder and records what's published, and puts both back however the test
 * returns.
 */
class GuiPluginsFixture
{
    State *const state;
    const bool alive_org;

public:
    const std::string service = "com.victronenergy.extensionmanager";
    const std::filesystem::path apps = std::filesystem::temp_directory_path() / ("dbus-flashmq-gui-test-" + std::to_string(getpid()));
    std::vector<std::pair<std::string, std::string>> published;

    GuiPluginsFixture(State *state) :
        state(state),
        alive_org(state->alive)
    {
        state->alive = true;
        state->guiCustomizations = GuiCustomizations(apps / "run", apps / "conf");
        TesterGlobals::getInstance()->published = &published;
    }

    ~GuiPluginsFixture()
    {
        state->remove_dbus_service(service);
        TesterGlobals::getInstance()->published = nullptr;
        state->guiCustomizations = GuiCustomizations();
        state->alive = alive_org;
        std::filesystem::remove_all(apps);
    }

    GuiPluginsFixture(const GuiPluginsFixture &) = delete;
    GuiPluginsFixture &operator=(const GuiPluginsFixture &) = delete;

    // Install a plugin file as the extension manager does, in a folder like "GxApps/<ID>" below its collection's root.
    void install(const std::string &folder, const std::string &plugin, const std::string &content)
    {
        const std::filesystem::path dir = apps / (folder.starts_with("GxPartnerPack/") ? "conf" : "run") / folder / "gui-v2";
        std::filesystem::create_directories(dir);
        std::ofstream(dir / (plugin + ".json")) << content;
    }

    // The extension manager's reply to GetItems (instance not yet known), or an ItemsChanged signal.
    void receive(const std::vector<std::pair<std::string, TestDbusValue>> &values, bool items_changed_signal = true)
    {
        published.clear();
        auto items = items_changed(service, values);
        state->add_dbus_to_mqtt_mapping(service, items, items_changed_signal);
    }

    // The payloads published to N/<vrm>/GuiCustomizations/<path> since the last receive or request.
    std::vector<std::string> payloads(const std::string &path) const
    {
        std::vector<std::string> result;
        for (const auto &[topic, payload] : published)
            if (topic == "N/" + state->unique_vrm_id + "/GuiCustomizations/" + path)
                result.push_back(payload);
        return result;
    }

    // The names in each Applist published since the last receive or request.
    std::vector<std::vector<std::string>> applists() const
    {
        std::vector<std::vector<std::string>> result;
        for (const std::string &payload : payloads("Applist"))
        {
            std::vector<std::string> &names = result.emplace_back();
            for (const auto &each : nlohmann::json::parse(payload))
                names.push_back(each["name"]);
            std::sort(names.begin(), names.end());
        }
        return result;
    }

    // Ask as gui-v2 does: R/<vrm>/GuiCustomizations[/<path>].
    void request(const std::string &path = "")
    {
        published.clear();
        const std::string topic = "R/" + state->unique_vrm_id + "/GuiCustomizations" + (path.empty() ? "" : "/" + path);
        state->handle_read(topic, splitToVector(topic, '/'));
    }

    std::string info(const std::string &plugin)
    {
        request();
        const std::vector<std::string> infos = payloads("Apps/" + plugin + "/info");
        return infos.empty() ? "" : infos.back();
    }

    // The names in the last Applist published since the last receive or request.
    std::vector<std::string> last_applist() const
    {
        const std::vector<std::vector<std::string>> all = applists();
        return all.empty() ? std::vector<std::string>{"(none published)"} : all.back();
    }

    std::string chunk(const std::string &plugin, int chunk_no)
    {
        const std::string path = "Apps/" + plugin + "/Chunks/" + std::to_string(chunk_no);
        request(path);
        const std::vector<std::string> chunks = payloads(path);
        return chunks.empty() ? "" : chunks.back();
    }
};

int gui_plugin_tests(State *state)
{
    using Plugins = std::vector<std::string>;
    using Applists = std::vector<std::vector<std::string>>;
    GuiPluginsFixture f(state);
    f.install("GxApps/first", "first.A", "first-a");
    f.install("GxApps/first", "first.B", "first-b");
    f.install("GxApps/second", "second.Main", std::string(4096, 'x') + "second");
    f.install("GxApps/third", "third.Main", "third");

    // Before the extension manager is known: an empty list.
    f.request();
    FMQ_COMPARE(f.applists(), (Applists{{}}));

    // Its GetItems reply has every app: the listed plugins of enabled apps. "broken"'s file is missing.
    f.receive({{"/DeviceInstance", 0},
               {"/GxApps/first/Enable", 1}, {"/GxApps/first/GuiV2Plugins", Plugins{"first.A", "first.B"}},
               {"/GxApps/second/Enable", 0}, {"/GxApps/second/GuiV2Plugins", Plugins{"second.Main"}},
               {"/GxApps/third/Enable", 1}, {"/GxApps/third/GuiV2Plugins", Plugins{"third.Main"}},
               {"/GxApps/broken/Enable", 1}, {"/GxApps/broken/GuiV2Plugins", Plugins{"broken.Main"}}}, false);
    FMQ_COMPARE(f.applists(), (Applists{{"first.A", "first.B", "third.Main"}}));

    // So does a signal changing several apps: one Applist for the whole message.
    f.receive({{"/GxApps/first/Enable", 0}, {"/GxApps/third/Enable", 0}});
    FMQ_COMPARE(f.applists(), Applists{{}});
    f.receive({{"/GxApps/first/Enable", 1}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A", "first.B"}}));

    // Enabling an app publishes at once; its plugin, of two chunks, can be fetched.
    f.receive({{"/GxApps/second/Enable", 1}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A", "first.B", "second.Main"}}));
    FMQ_COMPARE(nlohmann::json::parse(f.info("second.Main"))["chunk_count"], 2);
    FMQ_COMPARE(f.chunk("second.Main", 1), R"({"base64":"c2Vjb25k"})");

    // A value that didn't change publishes nothing.
    f.receive({{"/GxApps/first/Enable", 1}});
    FMQ_COMPARE(f.applists(), Applists{});

    // A loaded plugin isn't read again while its app stays enabled.
    const std::string first_a_info = f.info("first.A");
    f.install("GxApps/first", "first.A", "changed");
    f.receive({{"/GxApps/second/Enable", 0}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A", "first.B"}}));
    FMQ_COMPARE(f.info("first.A"), first_a_info);

    // A plugin no longer listed is dropped.
    f.receive({{"/GxApps/first/GuiV2Plugins", Plugins{"first.A"}}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A"}}));

    // Disabling drops an app's plugins; enabling it again reads its files again.
    f.receive({{"/GxApps/first/Enable", 0}});
    FMQ_COMPARE(f.applists(), (Applists{{}}));
    f.receive({{"/GxApps/first/Enable", 1}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A"}}));
    FMQ_COMPARE(f.info("first.A") != first_a_info, true);
    FMQ_COMPARE(f.chunk("first.A", 0), R"({"base64":"Y2hhbmdlZA=="})");

    // Removing an app makes its values invalid.
    f.receive({{"/GxApps/second/Enable", 1}});
    f.receive({{"/GxApps/second/Enable", std::monostate()}, {"/GxApps/second/GuiV2Plugins", std::monostate()}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A"}}));

    // The partner pack is read from its own root, and an <ID> there is separate from the same <ID> in apps.
    f.install("GxPartnerPack/first", "first.Branding", "branding");
    f.receive({{"/GxPartnerPack/first/Enable", 1}, {"/GxPartnerPack/first/GuiV2Plugins", Plugins{"first.Branding"}}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A", "first.Branding"}}));
    FMQ_COMPARE(f.chunk("first.Branding", 0), R"({"base64":"YnJhbmRpbmc="})");
    f.receive({{"/GxApps/first/Enable", 0}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.Branding"}}));
    f.receive({{"/GxApps/first/Enable", 1}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A", "first.Branding"}}));
    f.receive({{"/GxPartnerPack/first/Enable", 0}});
    FMQ_COMPARE(f.applists(), (Applists{{"first.A"}}));

    // The extension manager going away drops everything.
    f.published.clear();
    state->remove_dbus_service(f.service);
    FMQ_COMPARE(f.applists(), (Applists{{}}));

    return 0;
}

int pre_event_loop_test(void *data)
{
    FMQ_COMPARE(true, true);

    integration_permission_tests(data);
    read_only_vrm_mode_tests(data);
    gx_app_item_tests();
    gui_plugin_tests(static_cast<State*>(data));

    return 0;
}

int main(int argc, char **argv)
{
    (void) argc; (void)argv;

    tests_init_once();

    if (!crypt_match("hallo", "$2a$08$LBfjL0PfMBbjWxCzLBfjLurkA7K0tuDn44rNUXDBvatSgSqHvwaHS"))
    {
        throw std::runtime_error("crypt test failed.");
    }

    std::unordered_map<std::string, std::string> pluginOpts;

    TesterGlobals *globals = TesterGlobals::getInstance();
    globals->epoll_fd = epoll_create(1024);

    void *data = nullptr;;

    flashmq_plugin_main_init(pluginOpts);
    flashmq_plugin_allocate_thread_memory(&data, pluginOpts);

    flashmq_plugin_init(data, pluginOpts, false);

    pre_event_loop_test(data);

    struct epoll_event events[MAX_EVENTS];
    memset(&events, 0, sizeof (struct epoll_event)*MAX_EVENTS);

    while (true)
    {
        const uint32_t next_task_delay = globals->delayedTasks.getTimeTillNext();
        const uint32_t epoll_wait_time = std::min<uint32_t>(next_task_delay, 100);

        const int num_fds = epoll_wait(globals->epoll_fd, events, MAX_EVENTS, static_cast<int>(epoll_wait_time));

        if (epoll_wait_time == 0)
        {
            globals->delayedTasks.performAll();
        }

        if (num_fds < 0)
        {
            if (errno == EINTR)
                continue;
        }

        for (int i = 0; i < num_fds; i++)
        {
            int cur_fd = events[i].data.fd;

            auto pos = globals->watchedFds.find(cur_fd);
            if (pos != globals->watchedFds.end())
            {
                std::weak_ptr<void> &p = pos->second;
                flashmq_plugin_poll_event_received(data, cur_fd, events[i].events, p);
            }
        }
    }

    flashmq_plugin_deinit(data, pluginOpts, false);

    flashmq_plugin_deallocate_thread_memory(data, pluginOpts);
    flashmq_plugin_main_deinit(pluginOpts);

    if (failCount > 0)
        return 66;

    return 0;
}

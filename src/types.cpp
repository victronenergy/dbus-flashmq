#include "types.h"

#include <sstream>

#include "exceptions.h"
#include "vendor/flashmq_plugin.h"
#include "vendor/json.hpp"

using namespace dbus_flashmq;


ValueMinMax &ValueMinMax::operator=(const ValueMinMax &other)
{
    if (this == &other)
        return *this;

    // We don't update from uninitialized values. This proved necessary because there are signals that generate incomplete instantations of
    // this type, of which several are required to complete the picture. So, when we get a signal with only a 'max', we don't want to set
    // value back to nothing.
    if (other.value)
        this->value = other.value;

    // Because a ValueMinMax is also created by signals that may only contain a value dict item, we need to prevent erasing the min/max.
    if (other.min)
        this->min = other.min;
    if (other.max)
        this->max = other.max;

    return *this;
}


std::string Item::join_paths_with_slash(const std::string &a, const std::string &b)
{
    std::string result = a + "/" + b;
    char prev = 0;
    result.erase(std::remove_if(result.begin(), result.end(), [&prev](char c) {
        if (c == prev && c == '/')
            return true;
        prev = c;
        return false;
    }), result.end());
    return result;
}

/**
 * @brief Item::set_path stores the path with a leading slash.
 * @param path
 *
 * There are discrepancies between older and newer dbus methods wether the leading slash is used.
 */
std::string Item::prefix_path_with_slash(const std::string &path)
{
    std::string new_path;
    if (path.find('/') != 0)
        new_path.push_back('/');
    new_path.append(path);
    return new_path;
}

Item::Item(const std::string &path, const ValueMinMax &&value) :
    value(std::move(value)),
    path(prefix_path_with_slash(path))
{

}

Item::Item()
{

}

/**
 * @brief Item::from_get_items constructs an item as returned by the GetItems method on Victron dbus services.
 * @param iter pointing at the first dict entry in below example.
 * @return
 *
 * GetItems() returns arrays like these:
 *
 * array [
 *    dict entry(
 *       string "/Mgmt/ProcessName"
 *       array [
 *          dict entry(
 *             string "Value"
 *             variant                   string "/opt/victronenergy/dbus-systemcalc-py/dbus_systemcalc.py"
 *          )
 *          dict entry(
 *             string "Text"
 *             variant                   string "/opt/victronenergy/dbus-systemcalc-py/dbus_systemcalc.py"
 *          )
 *       ]
 *    )
 *    etc
 *  ]
 *
 * Null entry looks like (empty array):
 *
 * dict entry(
 *   string "/ProductId"
 *   array [
 *      dict entry(
 *         string "Value"
 *         variant                   array [
 *            ]
 *      )
 *      dict entry(
 *         string "Text"
 *         variant                   string "---"
 *      )
 *   ]
 * )
 *
 * This one parses one of those dict entries, containing a path as key and dict with text and value, to an Item.
 */
Item Item::from_get_items(DBusMessageIter *iter)
{
    int type = dbus_message_iter_get_arg_type(iter);

    if (type != DBUS_TYPE_DICT_ENTRY)
        throw ValueError("Expected array from dbus when constructing item.");

    DBusMessageIter dict_iter;
    dbus_message_iter_recurse(iter, &dict_iter);

    if (dbus_message_iter_get_arg_type(&dict_iter) != DBUS_TYPE_STRING)
        throw ValueError("Dict key should be string.");

    DBusBasicValue key;
    dbus_message_iter_get_basic(&dict_iter, &key);
    const std::string path(key.str);

    dbus_message_iter_next(&dict_iter);

    if (dbus_message_iter_get_arg_type(&dict_iter) != DBUS_TYPE_ARRAY)
        throw ValueError("Dict value should be array.");

    DBusMessageIter array_iter;
    dbus_message_iter_recurse(&dict_iter, &array_iter);

    ValueMinMax value;

    int value_type = 0;
    while ((value_type = dbus_message_iter_get_arg_type(&array_iter)) != DBUS_TYPE_INVALID)
    {
        if (value_type != DBUS_TYPE_DICT_ENTRY)
        {
            throw ValueError("Item can only be created from dict entries.");
        }

        DBusMessageIter one_item_iter;
        dbus_message_iter_recurse(&array_iter, &one_item_iter);

        DBusBasicValue key_v;
        dbus_message_iter_get_basic(&one_item_iter, &key_v);

        std::string key(key_v.str);

        dbus_message_iter_next(&one_item_iter);

        if (dbus_message_iter_get_arg_type(&one_item_iter) != DBUS_TYPE_VARIANT)
            throw ValueError("Value/Text elements in dict must be variant.");

        VeVariant val(&one_item_iter);

        if (key == "Value")
        {
            value.value = std::move(val);
        }

        if (key == "Max")
        {
            value.max = std::move(val);
        }

        if (key == "Min")
        {
            value.min = std::move(val);
        }

        dbus_message_iter_next(&array_iter);
    }

    Item item(path, std::move(value));
    return item;
}

/**
 * @brief Item::from_get_value
 * @param iter
 * @return Item
 *
 * GetValue() returns arrays like these:
 *
 *  variant       array [
 *       dict entry(
 *          string "History/Daily/18/TimeInFloat"
 *          variant                double 0
 *       )
 *       dict entry(
 *          string "History/Daily/29/TimeInBulk"
 *          variant                double 0
 *       )
 *       dict entry(
 *          string "Yield/Power"
 *          variant                double 251
 *       )
 *       etc
 *   ]
 *
 * This one parses one of those inner dict entries to an Item.
 */
Item Item::from_get_value(DBusMessageIter *iter, const std::string &path_prefix)
{
    const int type = dbus_message_iter_get_arg_type(iter);
    if (type != DBUS_TYPE_DICT_ENTRY)
        throw ValueError("Expected array from dbus when constructing item.");

    DBusMessageIter dict_iter;
    dbus_message_iter_recurse(iter, &dict_iter);

    if (dbus_message_iter_get_arg_type(&dict_iter) != DBUS_TYPE_STRING)
        throw ValueError("Dict key should be string.");

    DBusBasicValue key;
    dbus_message_iter_get_basic(&dict_iter, &key);
    const std::string path = join_paths_with_slash(path_prefix, key.str);

    dbus_message_iter_next(&dict_iter);

    const int value_type = dbus_message_iter_get_arg_type(&dict_iter);
    if (value_type != DBUS_TYPE_VARIANT)
        throw ValueError("Expected array from dbus when constructing item.");

    ValueMinMax val2;
    val2.value = VeVariant(&dict_iter);

    Item item(path, std::move(val2));
    return item;
}

/**
 * @brief Item::from_properties_changed
 * @param msg
 * @return
 *
 * signal time=1691485092.671780 sender=:1.47 -> destination=(null destination) serial=8149 path=/Settings/Pump0/TankService; interface=com.victronenergy.BusItem; member=PropertiesChanged
 * array [
 *    dict entry(
 *       string "Value"
 *       variant             string "notanksensor"
 *    )
 *    dict entry(
 *       string "Text"
 *       variant             string "notanksensor"
 *    )
 *    dict entry(
 *       string "Min"
 *       variant             int32 0
 *    )
 *    dict entry(
 *       string "Max"
 *       variant             int32 0
 *    )
 *    dict entry(
 *       string "Default"
 *       variant             string "notanksensor"
 *    )
 * ]
 */
Item Item::from_properties_changed(DBusMessage *msg)
{
    int msg_type = dbus_message_get_type(msg);

    if (msg_type != DBUS_MESSAGE_TYPE_SIGNAL)
        throw std::runtime_error("In from_properties_changed: message is not a signal.");

    DBusMessageIter iter;
    dbus_message_iter_init(msg, &iter);

    const int type = dbus_message_iter_get_arg_type(&iter);
    if (type != DBUS_TYPE_ARRAY)
        throw ValueError("Expected array from dbus when constructing item.");

    const std::string path = dbus_message_get_path(msg);

    VeVariant v(&iter);

    ValueMinMax v2;
    v2.value = v.get_dict_val("Value");

    Item item(path, std::move(v2));
    return item;
}

std::string Item::as_json()
{
    if (!cache_json.v.empty())
        return cache_json.v;

    const bool mask = is_pincode() || is_ap_password();
    nlohmann::json j { {"value", value.value.as_json_value(mask)} };

    if (value.min)
        j["min"] = value.min.as_json_value();
    if (value.max)
        j["max"] = value.max.as_json_value();

    cache_json.v = j.dump();
    return cache_json.v;
}

void Item::set_partial_mapping_details(const std::string &service)
{
    this->service_name = service;
}

void Item::set_mapping_details(const std::string &vrm_id, const std::string &service, ServiceIdentifier instance)
{
    ShortServiceName short_service_name(service, instance);

    this->vrm_id = vrm_id;
    this->short_service_name = short_service_name;
    this->service_name = service;

    std::ostringstream topic_stream;
    topic_stream << "N" << "/" << this->vrm_id.get() << "/" << short_service_name << path.get();
    this->mqtt_publish_topic = topic_stream.str();
}

void Item::publish(bool null_payload)
{
    if (this->mqtt_publish_topic.get().empty())
        return;

    // Blocked entries
    if ((short_service_name.service_type() == "vebus" && path.get() == "/Interfaces/Mk2/Tunnel") || (short_service_name.service_type() == "paygo" && path.get() == "/LVD/Threshold"))
        return;

    std::string payload;

    if (!null_payload)
        payload = as_json();

    const bool retain = should_be_retained();

    // Now that we use retain very selectively, never unpublish it.
    if (!(retain && payload.empty()))
    {
        // Note that FlashMQ merely appends the packet to the TCP client's output buffer as bytes, and once you return control
        // to the main loop, this buffer is flushed. This is a prerequisite to being fast.
        flashmq_publish_message(this->mqtt_publish_topic.get(), 0, retain, payload);
    }
}

/**
 * @brief Item::get_value is const and returns on purpose, because this value should only be set through Item::set_value().
 * @return
 */
const ValueMinMax &Item::get_value() const
{
    return this->value;
}

void Item::set_value(const ValueMinMax &val)
{
    this->cache_json.v.clear();
    this->value = val;
}

const std::string &Item::get_path() const
{
    return this->path.get();
}

const std::string &Item::get_service_name() const
{
    const std::string &service = this->service_name.get();

    assert(!service.empty());

    if (service.empty())
    {
        flashmq_logf(LOG_WARNING, "Requesting get_service_name() when it's empty. This means 'set_mapping_details()' has not been called and is a bug.");
    }

    return service;
}

/**
 * @brief Even though we don't use retained message anymore, some paths are still handy to have as retained.
 * @return
 */
bool Item::should_be_retained() const
{
    return short_service_name.service_type() == "system" && path.get() == "/Serial";
}

bool Item::is_ap_password() const
{
    return short_service_name.service_type() == "settings" && path.get() == "/Settings/Services/AccessPointPassword";
}

bool Item::is_pincode() const
{
    return short_service_name.service_type() == "settings" && path.get() == "/Settings/Ble/Service/Pincode";
}

bool Item::is_vrm_portal_mode() const
{
    return short_service_name.service_type() == "settings" && path.get() == "/Settings/Network/VrmPortal";
}

bool Item::is_mqtt_local() const
{
    return short_service_name.service_type() == "settings" && path.get() == "/Settings/Services/MqttLocal";
}

// Whether path is com.victronenergy.extensionmanager's /GxApps/<ID>/<leaf> or /GxPartnerPack/<ID>/<leaf>, leaf starting with '/'.
static bool is_gx_app_path(const std::string &service, const std::string &p, std::string_view leaf)
{
    if (service != "com.victronenergy.extensionmanager" || !p.ends_with(leaf))
        return false;

    for (const std::string_view prefix : {"/GxApps/", "/GxPartnerPack/"})
    {
        const size_t slash = p.find('/', prefix.size());
        if (p.starts_with(prefix) && slash > prefix.size() && slash == p.size() - leaf.size())
            return true;
    }
    return false;
}

/**
 * @brief Whether this is com.victronenergy.extensionmanager's /GxApps/<ID>/Enable: whether the app is in use.
 */
bool Item::is_gx_app_enable() const
{
    return is_gx_app_path(get_service_name(), path.get(), "/Enable");
}

/**
 * @brief Whether this is com.victronenergy.extensionmanager's /GxApps/<ID>/GuiV2Plugins: the names of the app's gui-v2 plugins.
 */
bool Item::is_gx_app_gui_plugins() const
{
    return is_gx_app_path(get_service_name(), path.get(), "/GuiV2Plugins");
}

/**
 * @brief The "GxApps/<ID>" or "GxPartnerPack/<ID>" of an extension manager item's path: its folder below its collection's root.
 */
std::string Item::get_gx_app_folder() const
{
    const std::string &p = path.get();
    return p.substr(1, p.rfind('/') - 1);
}

/**
 * @brief Whether the value is 1. An invalid value, as sent when the path goes, isn't.
 */
bool Item::is_enabled() const
{
    return value.value.as_int<int>() == 1;
}

/**
 * @brief The strings in the value. An invalid value, as sent when the path goes, has none.
 */
std::vector<std::string> Item::get_string_list() const
{
    std::vector<std::string> result;
    if (value.value.get_type() != VeVariantType::Array)
        return result;

    for (const auto &each : value.value.as_json_value())
    {
        if (each.is_string())
            result.push_back(each.get<std::string>());
    }
    return result;
}












// VST3 discovery from moduleinfo.json, without loading plugin code.
// Hosting itself is in Vst3Host.cpp; bundles without moduleinfo.json are scanned by loading them.
#include "freestudio/plugins/Vst3Scan.hpp"

#include "MiniJson.hpp"

#include <fstream>
#include <sstream>

namespace freestudio::plugins {

std::vector<PluginInfo> parseVst3ModuleInfo(std::string_view text, const std::string& bundlePath, std::string& error)
{
    std::vector<PluginInfo> out;
    json::Value root;
    if (!json::Parser(text).parse(root) || root.type != json::Value::Object) {
        error = "moduleinfo.json is not valid JSON";
        return out;
    }
    std::string factoryVendor;
    if (const auto* fi = root.get("Factory Info"))
        factoryVendor = fi->getString("Vendor");
    const auto* classes = root.get("Classes");
    if (!classes || classes->type != json::Value::Array) {
        error = "moduleinfo.json has no Classes array";
        return out;
    }
    for (const auto& c : classes->arr) {
        // Only audio processors are plugins; controllers and other classes are skipped.
        if (c.getString("Category") != "Audio Module Class")
            continue;
        PluginInfo info;
        info.format = PluginFormat::Vst3;
        info.id = c.getString("CID");
        info.name = c.getString("Name");
        info.vendor = c.getString("Vendor").empty() ? factoryVendor : c.getString("Vendor");
        info.version = c.getString("Version");
        info.path = bundlePath;
        std::string sub;
        if (const auto* sc = c.get("Sub Categories"); sc && sc->type == json::Value::Array) {
            for (const auto& s : sc->arr) {
                if (!sub.empty())
                    sub += '|';
                sub += s.str;
            }
        }
        info.category = sub;
        info.kind = kindFromVst3SubCategories(sub);
        info.hasMidiInput = info.kind == PluginKind::Instrument;
        info.audioInputs = info.kind == PluginKind::Instrument ? 0 : 2;
        info.audioOutputs = 2;
        if (!info.id.empty())
            out.push_back(std::move(info));
    }
    return out;
}

std::vector<PluginInfo> scanVst3Bundle(const std::string& bundlePath, std::string& error)
{
    const std::string file = bundlePath + "/Contents/Resources/moduleinfo.json";
    std::ifstream in(file);
    if (!in) {
        // Bundles from before VST 3.7.5 have no moduleinfo.json; listing them needs the SDK
        // module loader, which arrives with VST3 hosting.
        error = "no moduleinfo.json (older VST3 bundle, needs a load-based scan)";
        return {};
    }
    std::stringstream ss;
    ss << in.rdbuf();
    return parseVst3ModuleInfo(ss.str(), bundlePath, error);
}

} // namespace freestudio::plugins

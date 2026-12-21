#include "freestudio/plugins/PluginScanner.hpp"

#include "Process.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

namespace freestudio::plugins {

namespace {

std::vector<std::string> splitColon(const char* s)
{
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ':'))
        if (!item.empty())
            out.push_back(item);
    return out;
}

std::string home()
{
    const char* h = std::getenv("HOME");
    return h ? h : "";
}

/// Latest mtime of a file, or of every file in a bundle, in nanoseconds. Cheap enough for
/// hundreds of bundles and catches in-place updates by package managers.
std::int64_t fingerprint(const fs::path& p)
{
    std::error_code ec;
    auto stampOf = [](const fs::path& f) -> std::int64_t {
        std::error_code e;
        auto t = fs::last_write_time(f, e);
        return e ? 0 : static_cast<std::int64_t>(t.time_since_epoch().count());
    };
    std::int64_t best = stampOf(p);
    if (fs::is_directory(p, ec))
        for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            best = std::max(best, stampOf(it->path()));
    return best;
}

std::vector<PluginInfo> parseHelperOutput(const std::string& out, std::string& error)
{
    std::vector<PluginInfo> plugins;
    std::istringstream in(out);
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("plugin\t", 0) == 0) {
            if (auto p = deserialize(line))
                plugins.push_back(std::move(*p));
        } else if (line.rfind("error\t", 0) == 0) {
            error = unescapeField(line.substr(6));
        }
    }
    return plugins;
}

} // namespace

std::string findHostExecutable()
{
    if (const char* e = std::getenv("FREESTUDIO_PLUGIN_HOST"); e && *e)
        return e;
    std::error_code ec;
    const auto self = fs::read_symlink("/proc/self/exe", ec);
    if (ec)
        return "freestudio-plugin-host";
    for (const auto& candidate : {self.parent_path() / "freestudio-plugin-host",
                                  self.parent_path().parent_path() / "libexec/freestudio/freestudio-plugin-host"})
        if (fs::exists(candidate, ec))
            return candidate.string();
    return "freestudio-plugin-host";
}

std::vector<std::string> defaultSearchPaths(PluginFormat format)
{
    const std::string h = home();
    switch (format) {
    case PluginFormat::Clap:
        if (const char* e = std::getenv("CLAP_PATH"))
            return splitColon(e);
        return {h + "/.clap", "/usr/local/lib/clap", "/usr/lib/clap", "/app/extensions/Plugins/clap"};
    case PluginFormat::Vst3:
        if (const char* e = std::getenv("VST3_PATH"))
            return splitColon(e);
        return {h + "/.vst3", "/usr/local/lib/vst3", "/usr/lib/vst3", "/app/extensions/Plugins/vst3"};
    case PluginFormat::Lv2:
        if (const char* e = std::getenv("LV2_PATH"))
            return splitColon(e);
        return {h + "/.lv2", "/usr/local/lib/lv2", "/usr/lib/lv2", "/app/extensions/Plugins/lv2"};
    }
    return {};
}

std::vector<std::string> findClapFiles(const std::vector<std::string>& roots)
{
    std::vector<std::string> out;
    for (const auto& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec))
            continue;
        for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::follow_directory_symlink |
                                                                   fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() > 8) {
                it.disable_recursion_pending();
                continue;
            }
            if (it->path().extension() == ".clap" && it->is_regular_file(ec))
                out.push_back(fs::canonical(it->path(), ec).string());
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<std::string> findVst3Bundles(const std::vector<std::string>& roots)
{
    std::vector<std::string> out;
    for (const auto& root : roots) {
        std::error_code ec;
        if (fs::path(root).extension() == ".vst3" && fs::exists(root, ec)) {
            out.push_back(fs::canonical(root, ec).string());  // a bundle given directly
            continue;
        }
        if (!fs::is_directory(root, ec))
            continue;
        for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::follow_directory_symlink |
                                                                   fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it->path().extension() == ".vst3") {
                out.push_back(fs::canonical(it->path(), ec).string());
                it.disable_recursion_pending();  // don't descend into the bundle
            } else if (it.depth() > 8) {
                it.disable_recursion_pending();
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

ScanReport scanPlugins(PluginRegistry& registry, const ScanOptions& opt)
{
    ScanReport report;
    struct Job {
        PluginFormat format;
        std::string path;      // "" for the LV2 world
        std::int64_t stamp;
    };
    std::vector<Job> jobs;
    std::mutex regMutex;

    auto want = [&](PluginFormat f) { return std::find(opt.formats.begin(), opt.formats.end(), f) != opt.formats.end(); };

    if (want(PluginFormat::Clap)) {
        const auto files = findClapFiles(opt.clapPaths.empty() ? defaultSearchPaths(PluginFormat::Clap) : opt.clapPaths);
        registry.removeMissing(PluginFormat::Clap, {files.begin(), files.end()});
        for (const auto& f : files)
            jobs.push_back({PluginFormat::Clap, f, fingerprint(f)});
    }
    if (want(PluginFormat::Vst3)) {
        const auto bundles = findVst3Bundles(opt.vst3Paths.empty() ? defaultSearchPaths(PluginFormat::Vst3) : opt.vst3Paths);
        registry.removeMissing(PluginFormat::Vst3, {bundles.begin(), bundles.end()});
        for (const auto& b : bundles)
            jobs.push_back({PluginFormat::Vst3, b, fingerprint(b)});
    }
    if (want(PluginFormat::Lv2)) {
        // LV2 discovery reads Turtle files only, no plugin code, so lilv does all bundles at once in
        // one helper run. The stamp covers every bundle folder, so any install or update rescans.
        std::int64_t stamp = 0;
        for (const auto& root : defaultSearchPaths(PluginFormat::Lv2)) {
            std::error_code ec;
            if (!fs::is_directory(root, ec))
                continue;
            for (const auto& b : fs::directory_iterator(root, ec))
                stamp = stamp * 31 + fingerprint(b.path());
        }
        jobs.push_back({PluginFormat::Lv2, "", stamp});
    }

    // Skip what the cache already knows.
    std::vector<Job> todo;
    for (auto& j : jobs) {
        const auto cached = registry.stampFor(j.format, j.path);
        if (!opt.force && cached && *cached == j.stamp)
            ++report.unchanged;
        else
            todo.push_back(std::move(j));
    }

    std::atomic<std::size_t> next{0};
    auto worker = [&] {
        while (true) {
            const auto i = next.fetch_add(1);
            if (i >= todo.size())
                return;
            const Job& j = todo[i];
            if (opt.progress)
                opt.progress(j.path.empty() ? std::string("LV2 plugins") : j.path);

            std::vector<std::string> argv{opt.helperPath, "--scan", std::string(toString(j.format)),
                                          j.path.empty() ? std::string("-") : j.path};
            // Bridged Windows plugins start Wine on first load, which can take far longer.
            const bool bridged = !j.path.empty() && isYabridgePath(j.path);
            const int timeout = bridged ? opt.timeoutMs * opt.bridgedTimeoutFactor : opt.timeoutMs;
            const auto r = detail::runWithTimeout(argv, timeout, opt.helperStderr);
            std::string error;
            auto found = parseHelperOutput(r.output, error);
            if (bridged)
                for (auto& p : found)
                    p.bridge = "yabridge";

            std::lock_guard lock(regMutex);
            ++report.scanned;
            if (j.format == PluginFormat::Lv2) {
                // One unit, but keep per-bundle paths so the browser can show where each plugin lives.
                std::set<std::string> paths;
                for (const auto& p : found)
                    paths.insert(p.path);
                registry.removeMissing(PluginFormat::Lv2, paths);
                std::map<std::string, std::vector<PluginInfo>> byPath;
                for (auto& p : found)
                    byPath[p.path].push_back(std::move(p));
                for (auto& [path, list] : byPath)
                    registry.replaceForPath(PluginFormat::Lv2, path, std::move(list), 0);
                registry.replaceForPath(PluginFormat::Lv2, "", {}, j.stamp);
                if (r.timedOut || r.signal) {
                    registry.recordFailure({PluginFormat::Lv2, "", "LV2 scan " + detail::describeFailure(r, timeout)}, 0);
                    ++report.failed;
                }
                continue;
            }
            if (r.timedOut || r.signal || (found.empty() && !error.empty()) || (found.empty() && r.exitCode != 0)) {
                std::string reason = detail::describeFailure(r, timeout);
                if (!error.empty())
                    reason = (r.timedOut || r.signal) ? reason + ": " + error : error;
                registry.recordFailure({j.format, j.path, reason}, j.stamp);
                ++report.failed;
            } else {
                registry.replaceForPath(j.format, j.path, std::move(found), j.stamp);
            }
        }
    };

    unsigned n = opt.jobs ? opt.jobs : std::max(1u, std::thread::hardware_concurrency());
    n = static_cast<unsigned>(std::min<std::size_t>(n, std::max<std::size_t>(1, todo.size())));
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < n; ++t)
        threads.emplace_back(worker);
    for (auto& t : threads)
        t.join();

    report.plugins = static_cast<int>(registry.plugins().size());
    return report;
}

} // namespace freestudio::plugins

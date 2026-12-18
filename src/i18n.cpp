#include "i18n.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace wu {

namespace {

std::string g_language = "en";

const std::unordered_map<std::string, std::string>& zh_table() {
    static const std::unordered_map<std::string, std::string> table = {
        // ---- CLI ----
        {"waybar-utils", "waybar-utils"},
        {"A small collection of utilities for waybar", "waybar 小工具集合"},
        {"Open the volume and audio device popup", "打开音量与输入/输出设备快捷面板"},
        {"Open the Wi-Fi / Ethernet popup", "打开 Wi-Fi / 以太网快捷面板"},
        {"Open CPU / memory / process details", "打开 CPU / 内存 / 进程资源详情"},
        {"Open calendar and Obsidian Tasks editor", "打开日历与 Obsidian Tasks 编辑页面"},
        {"Install to the user directory and optionally install dependencies", "安装到用户目录并可选择安装依赖"},
        {"Uninstall this tool (does not touch waybar/sway config)", "卸载本工具（不触碰 waybar/sway 配置）"},
        {"Show dependencies and install commands", "显示依赖与安装命令"},
        {"Check runtime environment and dependencies", "检查运行环境与依赖"},
        {"Print the waybar integration example", "打印 waybar 接入配置示例"},
        {"Also install dependencies with the system package manager", "同时用系统包管理器安装依赖"},
        {"Keep ~/.config/waybar-utils", "保留 ~/.config/waybar-utils"},
        {"Install dependencies with the system package manager", "调用系统包管理器安装依赖"},
        {"Usage: {} [command] [options]", "用法：{} [命令] [选项]"},
        {"Commands:", "命令："},
        {"Options:", "选项："},
        {"  -h, --help     Show this help message and exit", "  -h, --help     显示此帮助信息并退出"},
        {"Unknown command: {}", "未知命令：{}"},
        {"Installed to {}", "已安装到 {}"},
        {"Warning: {} already exists and is not a link created by this tool; not overwriting.",
         "警告：{} 已存在且不是本工具的链接，未覆盖。"},
        {"Command link: {}", "命令链接：{}"},
        {"Hint: make sure {} is in your PATH.", "提示：请确保 {} 在 PATH 中。"},
        {"Removed command link: {}", "已移除命令链接：{}"},
        {"Skipped {}: it does not point to {}", "跳过 {}：它不指向 {}"},
        {"Skipped {}: not a symlink.", "跳过 {}：它不是符号链接。"},
        {"Removed install directory: {}", "已移除安装目录：{}"},
        {"Removed config directory: {}", "已移除配置目录：{}"},
        {"No existing waybar-utils installation found.", "未发现已安装的 waybar-utils。"},
        {"Add on-click-right to the corresponding module in your waybar config (this tool never edits your config):",
         "在 waybar 配置中，为对应模块增加 on-click-right（本工具不会自动修改配置）："},
        {"You can also trigger it from a custom module:", "也可以使用自定义模块触发："},
        {"No supported package manager detected (apt/pacman/dnf/zypper/apk/xbps).",
         "未检测到受支持的包管理器（apt/pacman/dnf/zypper/apk/xbps）。"},
        {"Package manager: {}", "包管理器：{}"},
        {"Suggested packages:", "建议安装的依赖包："},
        {"Install command:", "安装命令："},
        {"Executing: {}", "执行：{}"},
        {"Installing dependencies requires root privileges, but sudo was not found.",
         "需要 root 权限安装依赖，但未找到 sudo。"},
        {"waybar-utils environment check:", "waybar-utils 环境检查："},
        {"Detected package manager: {}", "检测到的包管理器：{}"},
        {"Unknown", "未知"},
        {"wpctl (WirePlumber/PipeWire volume)", "wpctl (WirePlumber/PipeWire 音量)"},
        {"pactl (PulseAudio volume)", "pactl (PulseAudio 音量)"},
        {"nmcli (NetworkManager networking)", "nmcli (NetworkManager 网络)"},
        {"ps (process list)", "ps (进程列表)"},
        {"gtk-layer-shell (anchored popup panels, recommended)", "gtk-layer-shell（右下角锚定弹出面板，推荐）"},
        {"volume backend (either wpctl or pactl)", "音量后端（与 pactl 二选一）"},
        {"network panel", "网络面板"},
        {"CPU panel process stats", "CPU 面板进程统计"},
        {"anchors popups to the bottom-right corner", "将弹出面板锚定到右下角"},
        {"Hint: run `waybar-utils deps` to see install commands for missing dependencies.",
         "提示：可运行 `waybar-utils deps` 查看缺失依赖的安装命令。"},
        {"All checks passed.", "所有检查通过。"},

        // ---- Shared UI ----
        {"Close (Esc)", "关闭 (Esc)"},
        {"Cancel", "取消"},
        {"Select", "选择"},
        {"Save", "保存"},
        {"Edit", "编辑"},
        {"Delete", "删除"},
        {"Add", "添加"},
        {"Use", "使用"},
        {"Refresh", "刷新"},
        {"Loading...", "加载中..."},
        {"Mo", "一"},
        {"Tu", "二"},
        {"We", "三"},
        {"Th", "四"},
        {"Fr", "五"},
        {"Sa", "六"},
        {"Su", "日"},
        {"Connect", "连接"},
        {"Disconnect", "断开"},
        {"Connected", "已连接"},

        // ---- Volume ----
        {"Volume", "音量"},
        {"Volume Control", "音量控制"},
        {"PipeWire / WirePlumber", "PipeWire / WirePlumber"},
        {"PulseAudio / pactl", "PulseAudio / pactl"},
        {"No audio backend detected", "未检测到音频后端"},
        {"Output / Speakers", "输出设备 / 扬声器"},
        {"Input / Microphone", "输入设备 / 麦克风"},
        {"Mute", "静音"},
        {"Muted", "已静音"},
        {"No device found", "未找到设备"},
        {"No audio control tool available.\nPlease install WirePlumber (wpctl) or PulseAudio tools (pactl).",
         "没有可用的音频控制工具。\n请安装 WirePlumber (wpctl) 或 PulseAudio 工具 (pactl)。"},

        // ---- Network ----
        {"Network", "网络"},
        {"Network Settings", "网络设置"},
        {"Open Network Settings", "打开网络设置"},
        {"NetworkManager (nmcli) is not available.\nPlease make sure NetworkManager is installed and running, or install nmcli and try again.",
         "未检测到可用的 NetworkManager (nmcli)。\n请确认已安装并启动 NetworkManager，或安装 nmcli 后重试。"},
        {"Current Connection", "当前连接"},
        {"No network devices detected", "没有检测到网络设备"},
        {"Wi-Fi", "Wi-Fi"},
        {"Wi-Fi is disabled", "Wi-Fi 已关闭"},
        {"No Wi-Fi networks found", "未扫描到 Wi-Fi 网络"},
        {"Signal {}%", "信号 {}%"},
        {"Open network", "开放网络"},
        {"Signal {}% · {}", "信号 {}% · {}"},
        {"Ethernet", "以太网"},
        {"No Ethernet devices detected", "未检测到以太网设备"},
        {"Unable to toggle Wi-Fi", "无法切换 Wi-Fi"},
        {"Connect to {} failed", "连接 {} 失败"},
        {"Ethernet operation failed", "以太网操作失败"},
        {"Unknown error", "未知错误"},
        {"The saved connection failed. Please enter the password again:\n{}",
         "已保存的连接失败，请重新输入密码：\n{}"},
        {"Connect to {}", "连接到 {}"},
        {"Enter the Wi-Fi password for \"{}\":", "请输入 “{}” 的 Wi-Fi 密码："},
        {"Wi-Fi password", "Wi-Fi 密码"},

        // ---- CPU ----
        {"Resource Details", "资源使用详情"},
        {"CPU Usage", "CPU 使用率"},
        {"Memory & Swap", "内存与交换分区"},
        {"Temperature Sensors", "温度传感器"},
        {"Top Processes", "进程占用 Top"},
        {"--%", "--%"},
        {"Used {} / {}  (available {})", "已用 {} / {}  (可用 {})"},
        {"Swap used {} / {}", "Swap 已用 {} / {}"},
        {"Swap disabled", "未启用 Swap"},
        {"No temperature sensor data available", "没有可用的温度传感器数据"},
        {"Load: {}  Running/total processes: {}", "负载: {}    运行/总进程: {}"},
        {"Load: {}", "负载: {}"},
        {"Unable to initialize GTK (is a display available?)", "无法初始化 GTK（是否在图形环境中运行？）"},
        {"Uptime: {}", "运行时间: {}"},
        {"Unable to read process list", "无法读取进程列表"},
        {"PID    Process              CPU%   MEM%", "PID    进程                  CPU%   MEM%"},
        {"{} days {}", "{} 天 {}"},

        // ---- Calendar ----
        {"Calendar Todo", "日历 Todo"},
        {"Calendar / Todo", "日历 / Todo"},
        {"Enter vault path...", "输入 Vault 路径..."},
        {"Type a Vault path and press Enter, or pick one from history",
         "输入 Vault 路径后按回车，或从历史记录中选择"},
        {"Please enter a Vault path above or pick one from history; new tasks are written to Tasks.md in the Vault root by default.",
         "请在上方输入 Vault 路径或从历史中选择；新任务默认写入 Vault 根目录的 Tasks.md"},
        {"New tasks will be written to {}", "新任务将写入 {}"},
        {"Only due on selected date", "仅显示选中日期到期"},
        {"Show completed tasks", "显示已完成任务"},
        {"{} tasks in Vault", "Vault 中共 {} 条任务"},
        {"{} due on this date", "该日期到期 {} 条"},
        {"Please enter a Vault path above to load tasks", "请在上方输入 Vault 路径以加载任务"},
        {"No tasks match the current filter", "没有符合条件的任务"},
        {"No tasks due on this date", "该日期没有到期任务"},
        {"(no content)", "(无内容)"},
        {"Add new task...", "添加新任务..."},
        {"Use selected date as due date 📅", "使用选中日期作为截止日期 📅"},
        {"Showing {} / {} tasks", "显示 {} / {} 条任务"},
        {"Vault not selected", "未选择 Vault"},
        {"Vault path is not a valid directory: {}", "Vault 路径不是有效目录：{}}"},
        {"Please enter a Vault path above or pick one from history first.",
         "请先在上方输入 Vault 路径或从历史中选择。"},
        {"Failed to add task", "添加任务失败"},
        {"Failed to modify task", "修改任务失败"},
        {"Edit Task", "编辑任务"},
        {"Task content (Obsidian Tasks metadata such as 📅 due date and ⏳ are preserved):",
         "任务内容（可保留 📅 截止日期、⏳ 等 Obsidian Tasks 元数据）："},
        {"Failed to edit task", "编辑任务失败"},
        {"Delete this task?", "删除这条任务？"},
        {"Failed to delete task", "删除任务失败"},
        {"Task position changed, please refresh and try again", "任务位置已变化，请刷新后重试"},
    };
    return table;
}

std::string normalize_language(const std::string& lang) {
    std::string lower;
    lower.reserve(lang.size());
    for (unsigned char c : lang) {
        if (c == '-' || c == '_' || std::isspace(c)) {
            continue;
        }
        lower.push_back(static_cast<char>(std::tolower(c)));
    }
    return lower;
}

}  // namespace

void set_language(const std::string& lang) {
    std::string norm = normalize_language(lang);
    if (norm == "en" || norm.empty()) {
        g_language = "en";
    } else if (norm.rfind("zh", 0) == 0 || norm == "cn" || norm == "chinese" ||
               norm == "chs" || norm == "cht") {
        g_language = "zh";
    } else {
        g_language = "en";
    }
}

std::string current_language() { return g_language; }

std::string tr(const std::string& english) {
    if (g_language == "zh") {
        const auto& table = zh_table();
        auto it = table.find(english);
        if (it != table.end()) {
            return it->second;
        }
    }
    return english;
}

}  // namespace wu

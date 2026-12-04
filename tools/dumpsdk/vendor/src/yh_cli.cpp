// 命令行入口复用上游 UEDumper，不开启悬浮窗、不注入、不写游戏内存。
#include "Dumper.hpp"
#include "UE/UEMemory.hpp"
#include "UE/UEGameProfiles/YHLaohu.hpp"
#include <cerrno>
#include <cstdlib>
#include <sys/stat.h>
int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 4) { fprintf(stderr, "Usage: %s <pid> <new-output-dir> <probe|dump>\n", argv[0]); return 2; }
    if (std::string(argv[3]) != "probe" && std::string(argv[3]) != "dump") return 2;
    const pid_t pid = atoi(argv[1]);
    if (pid <= 0 || KittyMemoryEx::getProcessName(pid) != "com.hottagames.yh.laohu") {
        LOGE("Target identity mismatch"); return 3;
    }
    if (!UEMemory::kMgr.initialize(pid, EK_MEM_OP_SYSCALL, false) &&
        !UEMemory::kMgr.initialize(pid, EK_MEM_OP_IO, false)) { LOGE("Memory init failed"); return 4; }
    YHLaohuProfile profile;
    UEDumper dumper;
    if (!dumper.Init(&profile)) { LOGE("Init failed: %s", dumper.GetLastError().c_str()); return 5; }
    LOGI("Probe successful");
    if (std::string(argv[3]) == "probe") return 0;
    if (std::string(argv[3]) != "dump") return 2;
    // 仅允许新目录，避免上游 GUI 原有的递归删除行为。
    if (mkdir(argv[2], 0755) != 0) { LOGE("Output directory must not exist: %d", errno); return 6; }
    dumper.setDumpExeInfoNotify([](bool f){if(!f) LOGI("Dump executable info");});
    dumper.setDumpNamesInfoNotify([](bool f){if(!f) LOGI("Dump names info");});
    dumper.setDumpObjectsInfoNotify([](bool f){if(!f) LOGI("Dump objects info");});
    dumper.setDumpOffsetsInfoNotify([](bool f){if(!f) LOGI("Dump offsets info");});
    int last=-10;
    dumper.setDumpProgressCallback([&](const SimpleProgressBar &p){int n=p.getPercentage(); if(n>=last+10){last=n;LOGI("SDK progress: %d%%",n);}});
    std::unordered_map<std::string, BufferFmt> buffers;
    const bool ok = dumper.Dump(&buffers);
    for (const auto &entry : buffers) {
        const std::string path=std::string(argv[2])+"/"+entry.first;
        if (!entry.second.writeBufferToFile(path)) { LOGE("Save failed: %s",path.c_str()); return 7; }
        LOGI("Saved: %s (%zu bytes)",entry.first.c_str(),entry.second.read().size());
    }
    if (!ok) { LOGE("Dump failed: %s",dumper.GetLastError().c_str()); return 8; }
    LOGI("SDK dump complete: %s",argv[2]);
    return 0;
}

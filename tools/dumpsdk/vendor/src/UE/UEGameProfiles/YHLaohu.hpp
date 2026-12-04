#pragma once
#include "AutoFix.hpp"
#include <cstring>

// 异环官服当前 ARM64 模块的专用布局。所有常量取自本轮目标进程只读验证，
// 不读取其他本地项目。仅接受此 Build ID；不同版本必须重新取证，不能静默套用。
class YHLaohuProfile final : public AutoFixProfile {
    mutable UE_Offsets offsets_{};
    mutable bool ready_ = false;
    mutable pid_t verifiedPid_ = 0;
    mutable uintptr_t verifiedBase_ = 0;
public:
    YHLaohuProfile() : AutoFixProfile("com.hottagames.yh.laohu") {}
    std::string GetAppName() const override { return "异环 (YH/Hotta 官服)"; }
    bool isUsingCasePreservingName() const override { return false; }
    bool IsUsingFNamePool() const override { return true; }
    bool isUsingOutlineNumberName() const override { return false; }
    UE_Offsets *GetOffsets() const override {
        // 每个 Profile/PID 只扫描一次 ELF；属性遍历中重复 findMemElf 会显著阻塞。
        if (ready_ && verifiedPid_ == kMgr.processID()) return &offsets_;
        const auto elf=GetUnrealELF();
        ready_=false;
        const unsigned char expected[]={0xdb,0xe7,0x93,0xec,0x2d,0x7c,0x0d,0xb4,0x9f,0x33,0xe6,0x75,0x06,0x64,0xe1,0xf5,0xef,0x16,0xed,0xf2};
        unsigned char actual[sizeof(expected)]={};
        if(!elf.isValid() || !vm_rpm_ptr((void*)(elf.base()+0x318),actual,sizeof(actual)) || std::memcmp(actual,expected,sizeof(actual))!=0){
            LOGE("[YH] Unsupported libUnreal Build ID; refusing frozen layout"); return nullptr;
        }
        offsets_=UE_DefaultOffsets::UE5_03(false,false);
        // UObject.Name 位于 0x18，Number 位于 0x1c；不能因为初始对象 Number 为零
        // 就把整个 FName 误判成 4 字节。FField.Flags 实际位于 0x28。
        offsets_.FName.Size=8; offsets_.FName.Number=4;
        offsets_.FField.FlagsPrivate=0x28;
        offsets_.FProperty.ArrayDim=0x2c; offsets_.FProperty.ElementSize=0x30;
        offsets_.FProperty.PropertyFlags=0x38; // 8 字节对齐；0x34 是 padding，不是 flags。
        offsets_.FProperty.Offset_Internal=0x44; offsets_.FProperty.Size=0x70;
        // FFieldClass: Name/Id/CastFlags/ClassFlags/SuperClass，非旧版 Name/Super/Cast。
        offsets_.FFieldClass.SuperClass=0x20; offsets_.FFieldClass.CastFlags=0x10;
        offsets_.UFunction.EFunctionFlags=0xb0; offsets_.UFunction.NumParams=0xb4;
        offsets_.UFunction.ParamSize=0xb6; offsets_.UFunction.Func=0xd8;
        offsets_.TUObjectArray.NumElements=0x14; // 0x10 是 MaxElements，不能用于遍历上限。
        offsets_.UDataTable.RowMap=0x30;
        ready_=true;
        verifiedPid_=kMgr.processID(); verifiedBase_=elf.base();
        LOGI("[YH] Build ID verified: dbe793ec2d7c0db49f33e6750664e1f5ef16edf2");
        return &offsets_;
    }
protected:
    uintptr_t GetNamesPtr() const override { return GetOffsets()?GetUnrealELF().base()+0xfae4840:0; }
    uintptr_t GetGUObjectArrayPtr() const override { return GetOffsets()?GetUnrealELF().base()+0xfb3e668:0; }
    // 这些可选指针不是 SDK 必需项；未经确认绝不输出猜测的地址。
    uintptr_t GetMatrix() const override { return 0; }
    uintptr_t GetPhysx() const override { return 0; }
    uintptr_t GetFrameCount() const override { return 0; }
};

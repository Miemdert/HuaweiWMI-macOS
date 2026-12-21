#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOLocks.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/OSKextLib.h>
#include <string.h>

#define HWMI_BUFF_SIZE 0x100

// Huawei WMI method GUID: ABBC0F5B-8EA1-11D1-A000-C90629100000
// Stored in ACPI _WDG in mixed-endian (Microsoft EFI GUID) format:
static const uint8_t kHWMIMethodGUID[16] = {
    0x5B, 0x0F, 0xBC, 0xAB,
    0xA1, 0x8E,
    0xD1, 0x11,
    0xA0, 0x00,
    0xC9, 0x06, 0x29, 0x10, 0x00, 0x00
};

struct __attribute__((packed)) WDGEntry {
    uint8_t  guid[16];
    char     objectId[2];
    uint8_t  instanceCount;
    uint8_t  flags;
};

struct HWMIInfo {
    char     methodName[8];
    uint8_t  hasDirectGFRS;
    uint8_t  hasDirectSFRS;
    uint8_t  hasWMIMethod;
    uint8_t  reserved[5];
};

struct HWMIDirectIn {
    char     name[8];
    uint64_t arg;
};

enum {
    kHWMISelectorExecCmd    = 0,
    kHWMISelectorGetInfo    = 1,
    kHWMISelectorEvalDirect = 2,
    kHWMISelectorCount      = 3
};

class HuaweiWMI : public IOService {
    OSDeclareDefaultStructors(HuaweiWMI);

private:
    IOACPIPlatformDevice *fProvider { nullptr };
    IOLock               *fLock     { nullptr };
    char                  fMethodName[8] { 0 };
    bool                  fHasWMI   { false };
    bool                  fHasGFRS  { false };
    bool                  fHasSFRS  { false };

    bool parseWDG();
    IOReturn callWMIMethod(uint64_t cmd, uint8_t outBuf[HWMI_BUFF_SIZE]);

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;

    IOReturn execCommand(uint64_t cmd, uint8_t outBuf[HWMI_BUFF_SIZE]);
    IOReturn evalDirect(const char *name, uint64_t arg, uint8_t outBuf[HWMI_BUFF_SIZE]);
    void getInfo(HWMIInfo *info) const;
};

class HuaweiWMIUserClient : public IOUserClient {
    OSDeclareDefaultStructors(HuaweiWMIUserClient);

private:
    HuaweiWMI *fOwner { nullptr };
    task_t     fTask  { nullptr };

    static IOReturn sExecCmd(OSObject *target, void *ref, IOExternalMethodArguments *args);
    static IOReturn sGetInfo(OSObject *target, void *ref, IOExternalMethodArguments *args);
    static IOReturn sEvalDirect(OSObject *target, void *ref, IOExternalMethodArguments *args);

    static const IOExternalMethodDispatch sMethods[kHWMISelectorCount];

public:
    bool initWithTask(task_t owningTask, void *securityToken, UInt32 type, OSDictionary *properties) override;
    bool start(IOService *provider) override;
    IOReturn clientClose() override;
    IOReturn externalMethod(uint32_t selector,
                            IOExternalMethodArguments *arguments,
                            IOExternalMethodDispatch *dispatch,
                            OSObject *target,
                            void *reference) override;
};

#define super IOService
OSDefineMetaClassAndStructors(HuaweiWMI, IOService);

bool HuaweiWMI::parseWDG() {
    if (!fProvider) return false;

    OSObject *result = nullptr;
    IOReturn ret = fProvider->evaluateObject("_WDG", &result);
    if (ret != kIOReturnSuccess || !result) {
        IOLog("HuaweiWMI: _WDG evaluation failed (0x%x)\n", ret);
        if (result) result->release();
        return false;
    }

    OSData *wdg = OSDynamicCast(OSData, result);
    if (!wdg || wdg->getLength() < sizeof(WDGEntry)) {
        IOLog("HuaweiWMI: _WDG invalid data\n");
        result->release();
        return false;
    }

    const uint8_t *bytes = reinterpret_cast<const uint8_t *>(wdg->getBytesNoCopy());
    size_t count = wdg->getLength() / sizeof(WDGEntry);
    bool found = false;

    for (size_t i = 0; i < count; i++) {
        const auto *entry = reinterpret_cast<const WDGEntry *>(bytes + i * sizeof(WDGEntry));
        if (memcmp(entry->guid, kHWMIMethodGUID, 16) == 0) {
            fMethodName[0] = 'W';
            fMethodName[1] = 'M';
            fMethodName[2] = entry->objectId[0];
            fMethodName[3] = entry->objectId[1];
            fMethodName[4] = '\0';
            if (fProvider->validateObject(fMethodName) == kIOReturnSuccess) {
                found = true;
                IOLog("HuaweiWMI: found HWMI method %s (instances=%u, flags=0x%02x)\n",
                      fMethodName, entry->instanceCount, entry->flags);
                break;
            }
        }
    }

    result->release();
    return found;
}

IOService *HuaweiWMI::probe(IOService *provider, SInt32 *score) {
    if (!super::probe(provider, score)) return nullptr;

    IOACPIPlatformDevice *acpi = OSDynamicCast(IOACPIPlatformDevice, provider);
    if (!acpi) return nullptr;

    OSString *uid = OSDynamicCast(OSString, acpi->getProperty("_UID"));
    if (!uid || strcmp(uid->getCStringNoCopy(), "HWMI") != 0) {
        return nullptr;
    }

    if (score) *score += 1000;
    return this;
}

bool HuaweiWMI::start(IOService *provider) {
    if (!super::start(provider)) return false;

    fProvider = OSDynamicCast(IOACPIPlatformDevice, provider);
    if (!fProvider) return false;

    fLock = IOLockAlloc();
    if (!fLock) return false;

    fHasWMI  = parseWDG();
    fHasGFRS = (fProvider->validateObject("\\GFRS") == kIOReturnSuccess);
    fHasSFRS = (fProvider->validateObject("\\SFRS") == kIOReturnSuccess);

    IOLog("HuaweiWMI: started (WMI=%d method=%s, GFRS=%d, SFRS=%d)\n",
          fHasWMI, fHasWMI ? fMethodName : "none", fHasGFRS, fHasSFRS);

    setProperty("HuaweiWMIMethod", fHasWMI ? fMethodName : "none");
    setProperty("HuaweiHasDirectGFRS", fHasGFRS);
    setProperty("HuaweiHasDirectSFRS", fHasSFRS);

    registerService();
    return true;
}

void HuaweiWMI::stop(IOService *provider) {
    if (fLock) {
        IOLockFree(fLock);
        fLock = nullptr;
    }
    fProvider = nullptr;
    super::stop(provider);
}

IOReturn HuaweiWMI::callWMIMethod(uint64_t cmd, uint8_t outBuf[HWMI_BUFF_SIZE]) {
    if (!fProvider || !fHasWMI) return kIOReturnUnsupported;

    OSNumber *instNum   = OSNumber::withNumber(0ULL, 64);
    OSNumber *methodNum = OSNumber::withNumber(1ULL, 64);
    OSData   *inData    = OSData::withBytes(&cmd, sizeof(cmd));
    if (!instNum || !methodNum || !inData) {
        if (instNum) instNum->release();
        if (methodNum) methodNum->release();
        if (inData) inData->release();
        return kIOReturnNoMemory;
    }

    OSObject *params[3] = { instNum, methodNum, inData };
    OSObject *result = nullptr;

    IOReturn ret = fProvider->evaluateObject(fMethodName, &result, params, 3);
    instNum->release();
    methodNum->release();
    inData->release();

    if (ret != kIOReturnSuccess || !result) {
        if (result) result->release();
        return (ret != kIOReturnSuccess) ? ret : kIOReturnIOError;
    }

    memset(outBuf, 0, HWMI_BUFF_SIZE);
    IOReturn parseRet = kIOReturnError;

    if (OSData *data = OSDynamicCast(OSData, result)) {
        if (data->getLength() == 0x104) {
            const uint8_t *p = reinterpret_cast<const uint8_t *>(data->getBytesNoCopy());
            memcpy(outBuf, p + 4, HWMI_BUFF_SIZE);
            parseRet = kIOReturnSuccess;
        }
    } else if (OSArray *arr = OSDynamicCast(OSArray, result)) {
        if (arr->getCount() >= 2) {
            if (OSData *elem = OSDynamicCast(OSData, arr->getObject(1))) {
                size_t copyLen = elem->getLength();
                if (copyLen > HWMI_BUFF_SIZE) copyLen = HWMI_BUFF_SIZE;
                memcpy(outBuf, elem->getBytesNoCopy(), copyLen);
                parseRet = kIOReturnSuccess;
            }
        }
    }

    result->release();
    return parseRet;
}

IOReturn HuaweiWMI::execCommand(uint64_t cmd, uint8_t outBuf[HWMI_BUFF_SIZE]) {
    if (!fLock) return kIOReturnNotReady;

    IOLockLock(fLock);
    IOReturn ret = kIOReturnError;
    // Mirror huawei-wmi.c: retry once if firmware returns non-zero status byte
    for (int i = 0; i < 2; i++) {
        ret = callWMIMethod(cmd, outBuf);
        if (ret != kIOReturnSuccess) break;
        if (outBuf[0] == 0) break;
    }
    IOLockUnlock(fLock);

    if (ret != kIOReturnSuccess) return ret;
    return (outBuf[0] == 0) ? kIOReturnSuccess : kIOReturnNotFound;
}

IOReturn HuaweiWMI::evalDirect(const char *name, uint64_t arg, uint8_t outBuf[HWMI_BUFF_SIZE]) {
    if (!fProvider || !fLock || !name) return kIOReturnBadArgument;
    if (strcmp(name, "\\GFRS") != 0 && strcmp(name, "\\SFRS") != 0) {
        return kIOReturnNotPermitted;
    }
    if (fProvider->validateObject(name) != kIOReturnSuccess) {
        return kIOReturnUnsupported;
    }

    IOLockLock(fLock);
    OSNumber *argNum = OSNumber::withNumber(arg, 64);
    if (!argNum) {
        IOLockUnlock(fLock);
        return kIOReturnNoMemory;
    }

    OSObject *params[1] = { argNum };
    OSObject *result = nullptr;
    IOReturn ret = fProvider->evaluateObject(name, &result, params, 1);
    argNum->release();
    IOLockUnlock(fLock);

    if (ret != kIOReturnSuccess || !result) {
        if (result) result->release();
        return (ret != kIOReturnSuccess) ? ret : kIOReturnIOError;
    }

    memset(outBuf, 0, HWMI_BUFF_SIZE);
    if (OSData *data = OSDynamicCast(OSData, result)) {
        size_t n = data->getLength();
        if (n > HWMI_BUFF_SIZE) n = HWMI_BUFF_SIZE;
        memcpy(outBuf, data->getBytesNoCopy(), n);
        ret = kIOReturnSuccess;
    } else {
        ret = kIOReturnError;
    }
    result->release();
    return ret;
}

void HuaweiWMI::getInfo(HWMIInfo *info) const {
    if (!info) return;
    memset(info, 0, sizeof(*info));
    strlcpy(info->methodName, fMethodName, sizeof(info->methodName));
    info->hasDirectGFRS = fHasGFRS ? 1 : 0;
    info->hasDirectSFRS = fHasSFRS ? 1 : 0;
    info->hasWMIMethod  = fHasWMI  ? 1 : 0;
}

// ============================================================
// UserClient
// ============================================================

#undef super
#define super IOUserClient
OSDefineMetaClassAndStructors(HuaweiWMIUserClient, IOUserClient);

const IOExternalMethodDispatch HuaweiWMIUserClient::sMethods[kHWMISelectorCount] = {
    { // 0: execCmd(scalarIn=1 uint64, structOut=256 bytes)
        &HuaweiWMIUserClient::sExecCmd,
        1, 0,
        0, HWMI_BUFF_SIZE
    },
    { // 1: getInfo(structOut=HWMIInfo)
        &HuaweiWMIUserClient::sGetInfo,
        0, 0,
        0, sizeof(HWMIInfo)
    },
    { // 2: evalDirect(structIn=HWMIDirectIn, structOut=256 bytes)
        &HuaweiWMIUserClient::sEvalDirect,
        0, sizeof(HWMIDirectIn),
        0, HWMI_BUFF_SIZE
    }
};

bool HuaweiWMIUserClient::initWithTask(task_t owningTask, void *securityToken, UInt32 type, OSDictionary *properties) {
    if (!super::initWithTask(owningTask, securityToken, type, properties)) return false;
    fTask = owningTask;
    return true;
}

bool HuaweiWMIUserClient::start(IOService *provider) {
    if (!super::start(provider)) return false;
    fOwner = OSDynamicCast(HuaweiWMI, provider);
    return (fOwner != nullptr);
}

IOReturn HuaweiWMIUserClient::clientClose() {
    if (!isInactive()) terminate();
    return kIOReturnSuccess;
}

IOReturn HuaweiWMIUserClient::externalMethod(uint32_t selector,
                                             IOExternalMethodArguments *arguments,
                                             IOExternalMethodDispatch *dispatch,
                                             OSObject *target,
                                             void *reference) {
    if (selector >= kHWMISelectorCount) return kIOReturnUnsupported;
    dispatch = const_cast<IOExternalMethodDispatch *>(&sMethods[selector]);
    target = this;
    return super::externalMethod(selector, arguments, dispatch, target, reference);
}

IOReturn HuaweiWMIUserClient::sExecCmd(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *me = OSDynamicCast(HuaweiWMIUserClient, target);
    if (!me || !me->fOwner) return kIOReturnNotAttached;
    uint64_t cmd = args->scalarInput[0];
    auto *outBuf = reinterpret_cast<uint8_t *>(args->structureOutput);
    return me->fOwner->execCommand(cmd, outBuf);
}

IOReturn HuaweiWMIUserClient::sGetInfo(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *me = OSDynamicCast(HuaweiWMIUserClient, target);
    if (!me || !me->fOwner) return kIOReturnNotAttached;
    me->fOwner->getInfo(reinterpret_cast<HWMIInfo *>(args->structureOutput));
    return kIOReturnSuccess;
}

IOReturn HuaweiWMIUserClient::sEvalDirect(OSObject *target, void *, IOExternalMethodArguments *args) {
    auto *me = OSDynamicCast(HuaweiWMIUserClient, target);
    if (!me || !me->fOwner) return kIOReturnNotAttached;
    const auto *in = reinterpret_cast<const HWMIDirectIn *>(args->structureInput);
    char nameBuf[8];
    memcpy(nameBuf, in->name, sizeof(nameBuf));
    nameBuf[7] = '\0';
    return me->fOwner->evalDirect(nameBuf, in->arg, reinterpret_cast<uint8_t *>(args->structureOutput));
}

// Kext entry stubs
extern "C" {
kern_return_t HuaweiWMI_start(kmod_info_t *, void *) { return KERN_SUCCESS; }
kern_return_t HuaweiWMI_stop(kmod_info_t *, void *)  { return KERN_SUCCESS; }
}
KMOD_EXPLICIT_DECL(com.miendert.HuaweiWMI, "1.0.0", HuaweiWMI_start, HuaweiWMI_stop)
__attribute__((visibility("default"))) kmod_start_func_t *_realmain = HuaweiWMI_start;
__attribute__((visibility("default"))) kmod_stop_func_t  *_antimain = HuaweiWMI_stop;
__attribute__((visibility("default"))) int _kext_apple_cc = __APPLE_CC__;

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/ps/IOPSKeys.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HWMI_BUFF_SIZE 0x100

// HWMI command IDs (identical to Linux huawei-wmi.c)
enum {
    TEMP_GET           = 0x00000202ULL, // \GTMP
    BATTERY_THRESH_GET = 0x00001103ULL, // \GBTT
    BATTERY_THRESH_SET = 0x00001003ULL, // \SBTT
    FN_LOCK_GET        = 0x00000604ULL, // \GFRS
    FN_LOCK_SET        = 0x00000704ULL, // \SFRS
    POWER_UNLOCK_GET   = 0x00000E04ULL, // \STUB (read)
    POWER_UNLOCK_SET   = 0x00000F04ULL, // \STUB (write)
    FAN_SPEED_GET      = 0x00000802ULL, // \GFNS
};

enum {
    kSelExecCmd    = 0,
    kSelGetInfo    = 1,
    kSelEvalDirect = 2,
};

typedef struct {
    char    methodName[8];
    uint8_t hasDirectGFRS;
    uint8_t hasDirectSFRS;
    uint8_t hasWMIMethod;
    uint8_t reserved[5];
} HWMIInfo;

typedef struct {
    char     name[8];
    uint64_t arg;
} HWMIDirectIn;

typedef struct {
    uint8_t     zone;
    const char *key;
    const char *labelEN;
    const char *labelRU;
} TempZone;

typedef struct {
    int percentage;
    int isPluggedIn;
} BatteryStatus;

static const TempZone kTempZones[] = {
    { 0x00, "cpu",  "CPU",      "CPU" },
    { 0x0e, "bat",  "Battery",  "Батарея" },
    { 0x08, "cntc", "VRM/NTC",  "VRM/NTC" },
    { 0x05, "tslo", "Board",    "Плата" },
    { 0x0b, "dntc", "Chassis",  "Корпус" },
    { 0x07, "tntc", "Thermal",  "Датчик TNTC" },
    { 0x0f, "tp0c", "TP0C",     "TP0C" },
    { 0x16, "tp04", "TP04",     "TP04" },
};
static const size_t kNumTempZones = sizeof(kTempZones) / sizeof(kTempZones[0]);

static io_connect_t gConn = IO_OBJECT_NULL;
static HWMIInfo gInfo;
static int gIsRu = 0;

static int detect_russian(void) {
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    int isRu = 0;
    if (langs && CFArrayGetCount(langs) > 0) {
        CFStringRef first = (CFStringRef)CFArrayGetValueAtIndex(langs, 0);
        if (first && CFStringGetTypeID() == CFGetTypeID(first)) {
            char buf[32] = {0};
            if (CFStringGetCString(first, buf, sizeof(buf), kCFStringEncodingUTF8)) {
                if (strncmp(buf, "ru", 2) == 0) isRu = 1;
            }
        }
    }
    if (langs) CFRelease(langs);
    if (!isRu) {
        const char *env = getenv("LC_ALL");
        if (!env || !*env) env = getenv("LANG");
        if (env && strncmp(env, "ru", 2) == 0) isRu = 1;
    }
    return isRu;
}

static const char *L(const char *en, const char *ru) {
    return gIsRu ? ru : en;
}

static int open_hwmi(void) {
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("HuaweiWMI"));
    if (!svc) {
        fprintf(stderr, "%s\n", L(
            "Error: HuaweiWMI service not found. Make sure HuaweiWMI.kext is loaded in OpenCore.",
            "Ошибка: сервис HuaweiWMI не найден. Убедитесь, что HuaweiWMI.kext загружен в OpenCore."
        ));
        return -1;
    }
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &gConn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, L(
            "Error: failed to open HuaweiWMIUserClient (0x%x).\n",
            "Ошибка: не удалось открыть HuaweiWMIUserClient (0x%x).\n"
        ), kr);
        return -1;
    }
    size_t outSize = sizeof(gInfo);
    kr = IOConnectCallStructMethod(gConn, kSelGetInfo, NULL, 0, &gInfo, &outSize);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, L(
            "Warning: getInfo returned 0x%x\n",
            "Предупреждение: getInfo вернул 0x%x\n"
        ), kr);
    }
    return 0;
}

static int hwmi_cmd(uint64_t cmd, uint8_t out[HWMI_BUFF_SIZE]) {
    size_t outSize = HWMI_BUFF_SIZE;
    kern_return_t kr = IOConnectCallMethod(gConn, kSelExecCmd, &cmd, 1, NULL, 0, NULL, NULL, out, &outSize);
    return (kr == KERN_SUCCESS) ? 0 : (int)kr;
}

static int hwmi_direct(const char *name, uint64_t arg, uint8_t out[HWMI_BUFF_SIZE]) {
    HWMIDirectIn in;
    memset(&in, 0, sizeof(in));
    strncpy(in.name, name, sizeof(in.name) - 1);
    in.arg = arg;
    size_t outSize = HWMI_BUFF_SIZE;
    kern_return_t kr = IOConnectCallStructMethod(gConn, kSelEvalDirect, &in, sizeof(in), out, &outSize);
    return (kr == KERN_SUCCESS) ? 0 : (int)kr;
}

static int get_battery(int *start, int *end) {
    uint8_t ret[HWMI_BUFF_SIZE] = {0};
    int err = hwmi_cmd(BATTERY_THRESH_GET, ret);
    if (err) return err;
    int i = HWMI_BUFF_SIZE - 1;
    do {
        if (start) *start = ret[i - 1];
        if (end)   *end   = ret[i];
    } while (i > 2 && !ret[i--]);
    return 0;
}

static int set_battery(int start, int end) {
    if (start < 0 || end < 0 || start > 100 || end > 100 || start > end) {
        fprintf(stderr, "%s\n", L(
            "Error: values must be in 0..100 and start <= end.",
            "Ошибка: значения должны быть 0..100 и start <= end."
        ));
        return -1;
    }
    uint64_t cmd = BATTERY_THRESH_SET | ((uint64_t)(uint8_t)start << 16) | ((uint64_t)(uint8_t)end << 24);
    uint8_t ret[HWMI_BUFF_SIZE] = {0};
    return hwmi_cmd(cmd, ret);
}

static int get_fnlock(int *on) {
    uint8_t ret[HWMI_BUFF_SIZE] = {0};
    int err = hwmi_cmd(FN_LOCK_GET, ret);
    if (err == 0 && ret[0] == 0) {
        int val = -1;
        int i = 1;
        do {
            val = (int)ret[i] - 1;
        } while (i < 0xff && !ret[i++]);
        if (val == 0 || val == 1) { *on = val; return 0; }
    }
    if (gInfo.hasDirectGFRS) {
        err = hwmi_direct("\\GFRS", 0, ret);
        if (err || ret[0] != 0) return -1;
        if (ret[1] == 1) { *on = 0; return 0; }
        if (ret[1] == 2) { *on = 1; return 0; }
    }
    return -1;
}

static int set_fnlock(int on) {
    uint8_t ret[HWMI_BUFF_SIZE] = {0};
    uint64_t val = on ? 2ULL : 1ULL;
    uint64_t cmd = FN_LOCK_SET | (val << 16);
    if (hwmi_cmd(cmd, ret) == 0 && ret[0] == 0) return 0;
    if (gInfo.hasDirectSFRS) {
        int err = hwmi_direct("\\SFRS", val << 16, ret);
        return (err == 0 && ret[0] == 0) ? 0 : -1;
    }
    return -1;
}

static int get_perf(int *on) {
    uint8_t ret[HWMI_BUFF_SIZE] = {0};
    int err = hwmi_cmd(POWER_UNLOCK_GET, ret);
    if (err) return err;
    *on = ret[1] ? 1 : 0;
    return 0;
}

static int set_perf(int on) {
    uint8_t ret[HWMI_BUFF_SIZE] = {0};
    uint64_t cmd = POWER_UNLOCK_SET | ((uint64_t)(on ? 1 : 0) << 16);
    return hwmi_cmd(cmd, ret);
}

static int get_fan_rpm(uint8_t idx, int *rpm) {
    uint8_t ret[HWMI_BUFF_SIZE] = {0};
    uint64_t cmd = FAN_SPEED_GET | ((uint64_t)idx << 16);
    int err = hwmi_cmd(cmd, ret);
    if (err) return err;
    *rpm = ret[1] | (ret[2] << 8);
    return 0;
}

static int get_temp(uint8_t zone, int *degC) {
    uint8_t ret[HWMI_BUFF_SIZE] = {0};
    uint64_t cmd = TEMP_GET | ((uint64_t)zone << 16);
    int err = hwmi_cmd(cmd, ret);
    if (err != 0 || ret[0] != 0) return -1;
    *degC = (int)ret[2];
    return 0;
}

static void print_usage(const char *prog) {
    if (gIsRu) {
        printf("Использование: %s <команда> [аргументы]\n", prog);
        printf("  status                        Показать все параметры, вентиляторы и температуры\n");
        printf("  perf [get|on|off|toggle]      Производительный режим (Fn+P)\n");
        printf("  fnlock [get|on|off|toggle]    Режим кнопки Fn (on = F1-F12, off = медиа)\n");
        printf("  battery [get|off|<s> <e>]     Лимит заряда (например: battery 40 80)\n");
        printf("  fan                           Показать скорость вентиляторов (RPM)\n");
        printf("  temp                          Показать температуры датчиков (°C)\n");
        printf("  raw <0xCMD>                   Отправить 64-битную HWMI-команду и вывести ответ\n");
    } else {
        printf("Usage: %s <command> [args]\n", prog);
        printf("  status                        Show all settings, fan speeds and temperatures\n");
        printf("  perf [get|on|off|toggle]      Performance mode (Fn+P)\n");
        printf("  fnlock [get|on|off|toggle]    Fn key mode (on = F1-F12, off = media keys)\n");
        printf("  battery [get|off|<s> <e>]     Battery charge limit (e.g. battery 40 80)\n");
        printf("  fan                           Show fan speeds (RPM)\n");
        printf("  temp                          Show sensor temperatures (°C)\n");
        printf("  raw <0xCMD>                   Send raw 64-bit HWMI command and print response\n");
    }
}

static BatteryStatus getBatteryStatus(void) {
    BatteryStatus status = { .percentage = -1, .isPluggedIn = 0 };
    CFTypeRef blob = IOPSCopyPowerSourcesInfo();
    if (blob) {
        CFArrayRef sources = IOPSCopyPowerSourcesList(blob);
        if (sources) {
            CFIndex count = CFArrayGetCount(sources);
            for (CFIndex i = 0; i < count; i++) {
                CFTypeRef ps = CFArrayGetValueAtIndex(sources, i);
                CFDictionaryRef dict = IOPSGetPowerSourceDescription(blob, ps);
                if (dict) {
                    CFStringRef type = CFDictionaryGetValue(dict, CFSTR(kIOPSTypeKey));
                    if (type && CFStringCompare(type, CFSTR(kIOPSInternalBatteryType), 0) == kCFCompareEqualTo) {
                        CFNumberRef capacityNum = CFDictionaryGetValue(dict, CFSTR(kIOPSCurrentCapacityKey));
                        CFNumberRef maxNum = CFDictionaryGetValue(dict, CFSTR(kIOPSMaxCapacityKey));
                        if (capacityNum && maxNum) {
                            int capacity = 0, maxCapacity = 0;
                            if (CFNumberGetValue(capacityNum, kCFNumberIntType, &capacity) &&
                                CFNumberGetValue(maxNum, kCFNumberIntType, &maxCapacity) &&
                                maxCapacity > 0) {
                                status.percentage = (capacity * 100) / maxCapacity;
                            }
                        }
                        CFStringRef state = CFDictionaryGetValue(dict, CFSTR(kIOPSPowerSourceStateKey));
                        if (state && CFStringCompare(state, CFSTR(kIOPSACPowerValue), 0) == kCFCompareEqualTo) {
                            status.isPluggedIn = 1;
                        }
                        break; // Found internal battery
                    }
                }
            }
            CFRelease(sources);
        }
        CFRelease(blob);
    }
    return status;
}

int main(int argc, char **argv) {
    gIsRu = detect_russian();

    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        print_usage(argv[0]);
        return (argc < 2) ? 1 : 0;
    }

    if (open_hwmi() != 0) return 1;
    int rc = 0;
    const char *cmd = argv[1];

    if (strcmp(cmd, "status") == 0) {
        int s = 0, e = 0, fn = -1, pf = -1, rpm = -1;
        printf("WMI method: %s (GFRS=%d SFRS=%d)\n",
               gInfo.hasWMIMethod ? gInfo.methodName : "none",
               gInfo.hasDirectGFRS, gInfo.hasDirectSFRS);
        if (get_perf(&pf) == 0) printf("perf: %s\n", pf ? "on" : "off");
        else                    printf("perf: n/a\n");
        if (get_battery(&s, &e) == 0) printf("battery: %d %d\n", s, e);
        else                          printf("battery: n/a\n");
        if (get_fnlock(&fn) == 0) printf("fnlock: %s\n", fn ? "on" : "off");
        else                      printf("fnlock: n/a\n");
        if (get_fan_rpm(0, &rpm) == 0) printf("fan0: %d RPM\n", rpm);
        if (get_fan_rpm(1, &rpm) == 0 && rpm > 0) printf("fan1: %d RPM\n", rpm);
        for (size_t i = 0; i < kNumTempZones; i++) {
            int t = 0;
            if (get_temp(kTempZones[i].zone, &t) == 0 && t > 0 && t < 150) {
                printf("temp_%s: %d C\n", kTempZones[i].key, t);
            }
        }
    } else if (strcmp(cmd, "perf") == 0) {
        const char *sub = (argc >= 3) ? argv[2] : "get";
        int cur = 0;
        if (strcmp(sub, "get") == 0) {
            rc = get_perf(&cur);
            if (rc == 0) printf("%s\n", cur ? "on" : "off");
        } else if (strcmp(sub, "on") == 0) {
            BatteryStatus bat = getBatteryStatus();
                        if (bat.isPluggedIn || bat.percentage >= 20) {
            rc = set_perf(1);
            } else {
                fprintf(stderr, "%s\n", L(
                    "Error: cannot enable performance mode on battery below 20%.",
                    "Ошибка: невозможно включить производительный режим при заряде батареи ниже 20%."
                ));
                rc = 1;
            }
            if (rc == 0) printf("perf: on\n");
        } else if (strcmp(sub, "off") == 0) {
            rc = set_perf(0);
            if (rc == 0) printf("perf: off\n");
        } else if (strcmp(sub, "toggle") == 0) {
            if (get_perf(&cur) == 0) {
                rc = set_perf(!cur);
                if (rc == 0) printf("perf: %s\n", !cur ? "on" : "off");
            } else rc = 1;
        } else {
            print_usage(argv[0]); rc = 1;
        }
    } else if (strcmp(cmd, "fnlock") == 0) {
        const char *sub = (argc >= 3) ? argv[2] : "get";
        int cur = 0;
        if (strcmp(sub, "get") == 0) {
            rc = get_fnlock(&cur);
            if (rc == 0) printf("%s\n", cur ? "on" : "off");
        } else if (strcmp(sub, "on") == 0) {
            rc = set_fnlock(1);
            if (rc == 0) printf("fnlock: on\n");
        } else if (strcmp(sub, "off") == 0) {
            rc = set_fnlock(0);
            if (rc == 0) printf("fnlock: off\n");
        } else if (strcmp(sub, "toggle") == 0) {
            if (get_fnlock(&cur) == 0) {
                rc = set_fnlock(!cur);
                if (rc == 0) printf("fnlock: %s\n", !cur ? "on" : "off");
            } else rc = 1;
        } else {
            print_usage(argv[0]); rc = 1;
        }
    } else if (strcmp(cmd, "battery") == 0) {
        if (argc < 3 || strcmp(argv[2], "get") == 0) {
            int s = 0, e = 0;
            rc = get_battery(&s, &e);
            if (rc == 0) printf("%d %d\n", s, e);
        } else if (strcmp(argv[2], "off") == 0) {
            rc = set_battery(0, 100);
            if (rc == 0) printf("battery: 0 100\n");
        } else if (argc >= 4) {
            int s = atoi(argv[2]);
            int e = atoi(argv[3]);
            rc = set_battery(s, e);
            if (rc == 0) printf("battery: %d %d\n", s, e);
        } else {
            print_usage(argv[0]); rc = 1;
        }
    } else if (strcmp(cmd, "fan") == 0) {
        int rpm0 = -1, rpm1 = -1;
        if (get_fan_rpm(0, &rpm0) == 0) printf("fan0: %d RPM\n", rpm0);
        else rc = 1;
        if (get_fan_rpm(1, &rpm1) == 0 && rpm1 > 0) printf("fan1: %d RPM\n", rpm1);
    } else if (strcmp(cmd, "temp") == 0) {
        int any = 0;
        for (size_t i = 0; i < kNumTempZones; i++) {
            int t = 0;
            if (get_temp(kTempZones[i].zone, &t) == 0 && t > 0 && t < 150) {
                printf("%-12s %d °C\n", L(kTempZones[i].labelEN, kTempZones[i].labelRU), t);
                any = 1;
            }
        }
        if (!any) {
            fprintf(stderr, "%s\n", L("No temperature sensors available.", "Датчики температуры недоступны."));
            rc = 1;
        }
    } else if (strcmp(cmd, "raw") == 0 && argc >= 3) {
        uint64_t raw = strtoull(argv[2], NULL, 0);
        uint8_t ret[HWMI_BUFF_SIZE] = {0};
        rc = hwmi_cmd(raw, ret);
        printf("rc=0x%x status=0x%02x data:", rc, ret[0]);
        for (int i = 0; i < 16; i++) printf(" %02x", ret[i]);
        printf("\n");
    } else {
        print_usage(argv[0]);
        rc = 1;
    }

    if (gConn != IO_OBJECT_NULL) IOServiceClose(gConn);
    return (rc == 0) ? 0 : 1;
}

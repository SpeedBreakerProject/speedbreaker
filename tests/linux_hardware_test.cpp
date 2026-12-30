// Tests for linuxhw (runtime/report/linux_hardware.h): the power line and the
// memory modules of the logs' system summary, from files shaped like Linux's.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/linux_hardware_test.cpp -o build/linux_hardware_test
//   build/linux_hardware_test
#include <report/linux_hardware.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

static int g_failures = 0;
static void Is(const std::string& got, const char* want, const char* what)
{
    if (got == want)
        return;
    g_failures++;
    printf("  FAIL %s:\n    got  \"%s\"\n    want \"%s\"\n", what, got.c_str(), want);
}

static void Put(const std::filesystem::path& p, const char* text)
{
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

static void Power(const std::filesystem::path& sys)
{
    std::filesystem::path supply = sys / "class" / "power_supply", cpu = sys / "devices" / "system" / "cpu" / "cpu0" / "cpufreq";
    Is(linuxhw::PowerText((sys / "missing").string()), "no battery", "nothing there");

    // A Steam Machine: no supplies at all.
    Put(sys / "firmware" / "acpi" / "platform_profile", "balanced\n");
    Put(cpu / "scaling_governor", "powersave\n");
    Put(cpu / "energy_performance_preference", "balance_performance\n");
    Is(linuxhw::PowerText(sys.string()), "no battery; power profile balanced; CPU governor powersave (balance_performance)", "a desktop");

    // A wireless controller's battery isn't the machine's.
    Put(supply / "hid-1-battery" / "type", "Battery\n");
    Put(supply / "hid-1-battery" / "scope", "Device\n");
    Put(supply / "hid-1-battery" / "capacity", "40\n");
    Is(linuxhw::PowerText(sys.string()), "no battery; power profile balanced; CPU governor powersave (balance_performance)", "a controller's battery");

#ifndef _WIN32
    // Nor is it asked how full it is: here "capacity" and "status" are pipes
    // nobody writes to, as with a mouse that doesn't answer the kernel. Who
    // opens one waits for good; the alarm ends the test then.
    for (const char* name : { "capacity", "status" })
    {
        std::filesystem::remove(supply / "hid-1-battery" / name);
        if (mkfifo((supply / "hid-1-battery" / name).c_str(), 0600) != 0)
            Is("no pipe", "a pipe", "mkfifo");
    }
    alarm(20);
    Is(linuxhw::PowerText(sys.string()), "no battery; power profile balanced; CPU governor powersave (balance_performance)", "a mouse that doesn't answer");
    alarm(0);
#endif

    // A laptop, on battery, then plugged in by USB-C.
    Put(supply / "BAT0" / "type", "Battery\n");
    Put(supply / "BAT0" / "capacity", "81\n");
    Put(supply / "BAT0" / "status", "Discharging\n");
    Put(supply / "AC" / "type", "Mains\n");
    Put(supply / "AC" / "online", "0\n");
    Put(sys / "firmware" / "acpi" / "platform_profile", "low-power\n");
    std::filesystem::remove(cpu / "energy_performance_preference");
    Is(linuxhw::PowerText(sys.string()), "on battery, battery 81% (Discharging); power profile low-power; CPU governor powersave", "a laptop on battery");
    Put(supply / "ucsi-1" / "type", "USB\n");
    Put(supply / "ucsi-1" / "online", "1\n");
    Put(supply / "BAT0" / "status", "Charging\n");
    Is(linuxhw::PowerText(sys.string()), "on AC power, battery 81% (Charging); power profile low-power; CPU governor powersave", "a laptop on USB-C");
}

static void Memory(const std::filesystem::path& root)
{
    const std::string file = (root / "dmi-id").string();
    auto text = [&](const char* data) { Put(file, data); return linuxhw::MemoryModulesText(file); };
    Is(linuxhw::MemoryModulesText((root / "missing").string()), "", "no database");
    Is(text("I:1\nE:ID_VENDOR=Someone\nG:systemd\n"), "", "a database that says nothing of the memory");

    // A Steam Machine's (2026-12-29); the serial numbers are never taken.
    Is(text("I:4012345\nE:MEMORY_DEVICE_0_LOCATOR=DIMM 0\nE:MEMORY_DEVICE_0_SIZE=17179869184\nE:MEMORY_DEVICE_0_FORM_FACTOR=SODIMM\nE:MEMORY_DEVICE_0_TYPE=DDR5\n"
        "E:MEMORY_DEVICE_0_SPEED_MTS=5600\nE:MEMORY_DEVICE_0_SERIAL_NUMBER=12345678\nE:MEMORY_DEVICE_0_CONFIGURED_SPEED_MTS=5600\n"
        "E:MEMORY_DEVICE_1_SIZE=17179869184\nE:MEMORY_DEVICE_1_TYPE=DDR5\nE:MEMORY_DEVICE_1_SPEED_MTS=5600\nE:MEMORY_DEVICE_1_CONFIGURED_SPEED_MTS=5600\n"
        "E:MEMORY_ARRAY_NUM_DEVICES=2\n"), "2 x 16 GB DDR5 at 5600 MT/s", "two alike");
    // One module in a laptop with two slots: half of what the GPU could read; it runs slower than it could.
    Is(text("E:MEMORY_DEVICE_0_SIZE=17179869184\nE:MEMORY_DEVICE_0_TYPE=DDR5\nE:MEMORY_DEVICE_0_SPEED_MTS=5600\nE:MEMORY_DEVICE_0_CONFIGURED_SPEED_MTS=4800\n"
        "E:MEMORY_DEVICE_1_PRESENT=0\nE:MEMORY_ARRAY_NUM_DEVICES=2\n"), "1 x 16 GB DDR5 at 4800 MT/s in 2 slots", "one of two");
    Is(text("E:MEMORY_DEVICE_0_SIZE=8589934592\nE:MEMORY_DEVICE_0_TYPE=DDR5\nE:MEMORY_DEVICE_0_SPEED_MTS=4800\n"
        "E:MEMORY_DEVICE_1_SIZE=17179869184\nE:MEMORY_DEVICE_1_TYPE=DDR5\nE:MEMORY_DEVICE_1_SPEED_MTS=5600\nE:MEMORY_ARRAY_NUM_DEVICES=2\n"),
        "8 GB DDR5 at 4800 MT/s + 16 GB DDR5 at 5600 MT/s", "two different ones, no configured speed");
    // Soldered, in many small parts; more than nine of them.
    std::string many;
    for (int i = 0; i < 12; i++)
        many += "E:MEMORY_DEVICE_" + std::to_string(i) + "_SIZE=1610612736\nE:MEMORY_DEVICE_" + std::to_string(i) + "_TYPE=LPDDR5\n";
    Is(text(many.c_str()), "12 x 1.5 GB LPDDR5", "twelve parts, no speed");
    Is(text("E:MEMORY_DEVICE_0_SIZE\nE:MEMORY_DEVICE_x_SIZE=5\nE:MEMORY_DEVICE_\nE:MEMORY_DEVICE_0_SIZE=\n"), "", "damaged lines");
}

int main()
{
    std::filesystem::path root = std::filesystem::temp_directory_path() / ("linux_hardware_test_" + std::to_string(std::rand()) + std::to_string(uintptr_t(&g_failures) & 0xFFFF));
    std::filesystem::remove_all(root);
    Power(root / "sys");
    Memory(root);
    std::filesystem::remove_all(root);
    if (g_failures)
    {
        printf("%d FAILED\n", g_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}

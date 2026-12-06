const fs = require("node:fs");
const path = require("node:path");
const { execFileSync } = require("node:child_process");
const sdk = process.env.CANDLE_NRF5_SDK;
const bin = process.env.CANDLE_ARM_GCC_BIN;
if (!sdk || !bin) {
  throw new Error("Set CANDLE_NRF5_SDK to the Nordic SDK directory and CANDLE_ARM_GCC_BIN to the Arm toolchain bin directory");
}
const dir = path.resolve(process.argv[2] || __dirname);
const build = path.resolve(process.env.CANDLE_BENCH_BUILD_DIR || path.join(__dirname, "build"));
fs.mkdirSync(build, { recursive:true });
const cpu = ["-mcpu=cortex-m0","-mthumb","-mabi=aapcs","-mfloat-abi=soft"];
const ext = process.platform === "win32" ? ".exe" : "";
function run(program, args) {
  execFileSync(path.resolve(bin, "arm-none-eabi-" + program + ext), args, { stdio:"inherit" });
}
const component = relative => path.join(sdk, "components", relative);
const includes = ["device","toolchain","toolchain/gcc","toolchain/cmsis/include",
  "softdevice/s130/headers","softdevice/s130/headers/nrf51"].flatMap(dir => ["-isystem",component(dir)]);
const moduleDefines = ["-DNRF51","-DNRF51822_XXAA","-DSOFTDEVICE_PRESENT","-DS130","-D__HEAP_SIZE=0","-D__STACK_SIZE=1536"];
const common = [...cpu,...includes,...moduleDefines,"-Os","-ffunction-sections","-fdata-sections"];
const pin = process.env.CANDLE_LED_PIN ?? "1";
const activeLow = process.env.CANDLE_LED_ACTIVE_LOW ?? "0";
if (!/^(?:[0-9]|[12][0-9]|3[01])$/.test(pin) || !/^[01]$/.test(activeLow)) {
  throw new Error("CANDLE_LED_PIN must be 0-31 and CANDLE_LED_ACTIVE_LOW must be 0 or 1");
}
for (const [role, name] of ["coordinator","candle-a","candle-b"].entries()) {
  const elf = path.join(build,name + ".elf");
  run("gcc",[...common,"-Wall","-Wextra","-Werror","-std=c11",
    "-DCANDLE_ROLE=" + role,"-DCANDLE_LED_PIN=" + pin,"-DCANDLE_LED_ACTIVE_LOW=" + activeLow,
    path.join(dir,"blecandle-bench.c"),component("toolchain/system_nrf51.c"),
    component("toolchain/gcc/gcc_startup_nrf51.S"),
    "-L" + component("toolchain/gcc"),"-T" + path.join(dir,"blecandle-bench.ld"),
    "--specs=nano.specs","--specs=nosys.specs","-Wl,--gc-sections","-o",elf]);
  run("size",[elf]);
  run("objcopy",["-O","ihex",elf,path.join(build,name + ".hex")]);
}

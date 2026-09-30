// The five builds, and the fact that they are not five jobs but three pairs
// sharing two co-processor images. See docs/BUILD-AND-FLASH.md § 1.1.

export const BOARDS = [
  { id: "v1", label: "T-Display-P4 V1.0", coproc: "ESP32-C6" },
  { id: "v2", label: "T-Display-P4 V2.0", coproc: "ESP32-C5" },
  { id: "air", label: "T-Display-P4 AIR", coproc: "ESP32-C5" },
];

export const BUILDS = {
  coproc_c6: {
    board: "v1",
    role: "coproc",
    label: "Coprocesador",
    project: "coproc/firmware",
    buildDir: "build",
    target: "esp32c6",
    sdkconfig: "sdkconfig",
    app: "aether_coproc.bin",
  },
  t_display_p4: {
    board: "v1",
    role: "app",
    label: "Aether",
    project: ".",
    buildDir: "build_t_display_p4",
    target: "esp32p4",
    sdkconfig: "sdkconfig.t_display_p4",
    defaults: "sdkconfig.defaults;sdkconfig.defaults.t_display_p4",
    app: "aether.bin",
    // The P4 application EMBEDs the co-processor image and pushes it over the
    // link on boot, so this is not an ordering preference: the pair is one unit.
    embeds: "coproc_c6",
  },
  // ONE C5 IMAGE, TWO BOARDS. The co-processor firmware is one tree with the
  // chip as its build target; nothing in it is board-specific (the C5 build
  // takes only the shared sdkconfig.defaults and `set-target esp32c5`). V2 and
  // AIR therefore embed the same binary, and it is built once.
  coproc_c5: {
    board: "v2",
    role: "coproc",
    label: "Coprocesador",
    project: "coproc/firmware",
    buildDir: "build_c5",
    target: "esp32c5",
    sdkconfig: "sdkconfig.c5",
    app: "aether_coproc.bin",
    // Which other boards ship this same image. The manifest lists it under
    // each of them so the flasher can offer it wherever it is needed.
    alsoBoards: ["air"],
  },
  t_display_p4_v2: {
    board: "v2",
    role: "app",
    label: "Aether",
    project: ".",
    buildDir: "build_t_display_p4_v2",
    target: "esp32p4",
    sdkconfig: "sdkconfig.t_display_p4_v2",
    defaults: "sdkconfig.defaults;sdkconfig.defaults.t_display_p4_v2",
    app: "aether.bin",
    embeds: "coproc_c5",
  },
  t_display_p4_air: {
    board: "air",
    role: "app",
    label: "Aether",
    project: ".",
    buildDir: "build_t_display_p4_air",
    target: "esp32p4",
    sdkconfig: "sdkconfig.t_display_p4_air",
    defaults: "sdkconfig.defaults;sdkconfig.defaults.t_display_p4_air",
    app: "aether.bin",
    embeds: "coproc_c5",
  },
};

export const ORDER = [
  "coproc_c6",
  "t_display_p4",
  "coproc_c5",
  "t_display_p4_v2",
  "t_display_p4_air",
];

/** Where the P4 build expects to find the blob it embeds. */
export const EMBED_TARGET = "main/coproc_image.bin";

/** The blob the tree is left holding once a full build is done. */
export const EMBED_RESTORE_FROM = "coproc_c6";

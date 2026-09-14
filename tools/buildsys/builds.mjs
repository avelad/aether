// The four builds, and the fact that they are two pairs rather than four jobs.
// See docs/WEB-FLASHER.md § 1.1.

export const BOARDS = [
  { id: "v1", label: "T-Display-P4 V1.0", coproc: "ESP32-C6" },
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
  coproc_c5: {
    board: "air",
    role: "coproc",
    label: "Coprocesador",
    project: "coproc/firmware",
    buildDir: "build_c5",
    target: "esp32c5",
    sdkconfig: "sdkconfig.c5",
    app: "aether_coproc.bin",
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

export const ORDER = ["coproc_c6", "t_display_p4", "coproc_c5", "t_display_p4_air"];

/** Where the P4 build expects to find the blob it embeds. */
export const EMBED_TARGET = "main/coproc_image.bin";

/** The blob the tree is left holding once a full build is done. */
export const EMBED_RESTORE_FROM = "coproc_c6";

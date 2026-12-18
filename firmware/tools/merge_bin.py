# PlatformIO post-build: produces a single image flashable at 0x0 (bootloader + partitions + app)
# so the desktop app can install everything in one go. Output: .pio/build/deck/deck-full.bin
Import("env")  # noqa: F821
import os


def merge(source, target, env):
    build = env.subst("$BUILD_DIR")
    out = os.path.join(build, "deck-full.bin")
    images = []
    for off, path in env.get("FLASH_EXTRA_IMAGES", []):
        images += [env.subst(off), '"%s"' % env.subst(path)]
    images += [env.subst("$ESP32_APP_OFFSET"), '"%s"' % os.path.join(build, env.subst("${PROGNAME}.bin"))]
    cmd = " ".join(
        ['"%s"' % env.subst("$PYTHONEXE"), '"%s"' % env.subst("$OBJCOPY"), "--chip", "esp32s3", "merge_bin",
         "-o", '"%s"' % out, "--flash_mode", "keep", "--flash_freq", "keep", "--flash_size", "keep"] + images)
    print("Merging firmware image ->", out)
    env.Execute(cmd)


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge)  # noqa: F821

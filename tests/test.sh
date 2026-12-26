#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cc_test() {
    if [ -n "${ZIG:-}" ]; then "$ZIG" cc "$@"; else "${CC:-cc}" "$@"; fi
}
for f in module/*.sh module/META-INF/com/google/android/update-binary; do
    "${TEST_SHELL:-sh}" -n "$f"
done
for f in tests/*_test.sh; do
    "${TEST_SHELL:-sh}" "$f" > "$work/log" || { cat "$work/log"; exit 1; }
    tail -n 1 "$work/log"
done
cc_test -std=c11 -O2 -Ithird_party -Inative -Wall -Wextra -Werror \
    -DQ3_TEST native/depth_mask.c tests/depth_mask_test.c -o "$work/depth_mask" -lm
"$work/depth_mask"
cc_test -std=c11 -O2 -Ithird_party -Inative -Wall -Wextra -Werror -DQ3_TEST \
    native/layer.c native/depth_mask.c native/soft_math.c tests/loader_test.c -o "$work/loader" -lm
"$work/loader"
cc_test -std=c11 -O2 -Ithird_party -Inative -Wall -Wextra -Werror \
    native/soft_math.c tests/soft_math_test.c -o "$work/soft_math" -lm
"$work/soft_math"
filter_flag=
if grep -qs '^#define Q3_OPEN_FILTER ' native/shaders/soft_preprocess.h; then
    filter_flag=-DQ3_OPEN_FILTER=1
fi
# Optional live Vulkan compute test using a host Vulkan ICD and loader.
if [ "${TEST_VULKAN:-0}" = 1 ]; then
    cc_test -std=c11 -O2 -Ithird_party -Inative -Wall -Wextra -Werror \
        native/depth_vk.c tests/vulkan_test.c ${VK_LIBDIR:+-L"$VK_LIBDIR"} -lvulkan -o "$work/vulkan"
    "$work/vulkan"
    cc_test -std=c11 -O2 -Ithird_party -Inative -Wall -Wextra -Werror \
        native/scene_vk.c tests/scene_vk_test.c ${VK_LIBDIR:+-L"$VK_LIBDIR"} -lvulkan -o "$work/scene"
    "$work/scene"
    cc_test -std=c11 -O2 -Ithird_party -Inative -Wall -Wextra -Werror \
        $filter_flag native/depth_vk.c native/depth_mask.c tests/soft_vk_test.c ${VK_LIBDIR:+-L"$VK_LIBDIR"} -lvulkan -lm -o "$work/soft"
    "$work/soft"
fi

# Optional offscreen ES 3.1+ test using a host EGL implementation.
if [ "${TEST_GLES:-0}" = 1 ]; then
    cc_test -std=c11 -O2 -Ithird_party -Inative -Wall -Wextra -Werror \
        $filter_flag ${GL_INCDIR:+-I"$GL_INCDIR"} native/depth_gl.c tests/gl_test.c \
        ${GL_LIBDIR:+-L"$GL_LIBDIR"} -lEGL -lGLESv2 -o "$work/gles"
    "$work/gles"
fi

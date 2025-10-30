#include <green_skellilib.c>
#include <time.h>

int green_main() {
    awaken_dice((unsigned)time(NULL));

    printf("%d\n", bone_dice());

    size_t *bones = summon_bones(sizeof(size_t), 2);

    bones[0] = 2;
    bones[1] = 1;

    printf("%d\n", bones[0]);

    dissolve_bones(bones);

    return 0;
}

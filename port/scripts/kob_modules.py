"""The Seven Deadly Sins: Knights of Britannia (CUSA08054): which modules the port links, and how.

The eboot's DT_NEEDED game modules start at boot, in dependency order, as the PS4 dynamic linker
does. The Unity native plugins (Media/Plugins) and the NP Toolkit 2 module they need are linked
too, but start only when Mono opens them with sceKernelLoadStartModule (runtime_kob_loader.c).
The camera/VR modules in sce_module (libSceFace, libSceHand, ... libSceJobManager) are never
imported or requested by this build, so they are not linked.
"""

# Paths are relative to the game folder (the one with eboot.bin).
BOOT_MODULES = (
    'sce_module/libc.prx',
    'sce_module/libSceFios2.prx',
    'Media/Modules/mono-ps4.prx',
    'Media/Modules/MonoAssembliesPS4.prx',
)
LAZY_MODULES = (
    'sce_module/libSceNpToolkit2.prx',
    'Media/Plugins/cri_ware_unity.prx',
    'Media/Plugins/SavedGames.prx',
    'Media/Plugins/CommonDialog.prx',
    'Media/Plugins/UnityNpToolkit2.prx',
    'Media/Plugins/NpMatching2Wrapper_Native.prx',
    'Media/Plugins/ScreenShot_Native.prx',
    'Media/Plugins/SharePlay_Native.prx',
)
ALL_MODULES = BOOT_MODULES + LAZY_MODULES


def canonical_library(library):
    """libScePosix exports libkernel's functions with the same contracts (runtime.c does the same)."""
    return 'libkernel' if library == 'libScePosix' else library

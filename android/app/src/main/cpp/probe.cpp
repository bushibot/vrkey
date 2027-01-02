// vrkey probe - milestone 0.
// Does no rendering. It creates an OpenXR instance on the headset and logs
// exactly what the runtime offers, so the player is designed against measured
// facts instead of forum claims: runtime name/version, every instance
// extension, the system's swapchain limits, the view configuration, and -
// the decisive one - whether PRIMARY_STEREO offers ALPHA_BLEND, which is what
// compositing keyed video over passthrough needs.
//
//   adb logcat -s vrkeyprobe

#include <android_native_app_glue.h>
#include <android/log.h>

#define XR_USE_PLATFORM_ANDROID
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <cstring>
#include <string>
#include <vector>

#define TAG "vrkeyprobe"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

static const char *blendName(XrEnvironmentBlendMode m) {
    switch (m) {
        case XR_ENVIRONMENT_BLEND_MODE_OPAQUE:      return "OPAQUE";
        case XR_ENVIRONMENT_BLEND_MODE_ADDITIVE:    return "ADDITIVE";
        case XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND: return "ALPHA_BLEND";
        default:                                    return "unknown";
    }
}

static const char *viewCfgName(XrViewConfigurationType t) {
    switch (t) {
        case XR_VIEW_CONFIGURATION_TYPE_PRIMARY_MONO:   return "PRIMARY_MONO";
        case XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO: return "PRIMARY_STEREO";
        default:                                        return "other";
    }
}

static bool initLoader(android_app *app) {
    PFN_xrInitializeLoaderKHR fn = nullptr;
    if (XR_FAILED(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                        (PFN_xrVoidFunction *)&fn)) || !fn) {
        LOGE("xrInitializeLoaderKHR not available");
        return false;
    }
    XrLoaderInitInfoAndroidKHR info{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    info.applicationVM      = app->activity->vm;
    info.applicationContext = app->activity->clazz;
    XrResult r = fn((const XrLoaderInitInfoBaseHeaderKHR *)&info);
    LOGI("xrInitializeLoaderKHR -> %d", (int)r);
    return XR_SUCCEEDED(r);
}

// The Pico runtime may predate OpenXR 1.1, so try the loader's version and
// fall back to 1.0 rather than guessing which one it accepts.
static XrInstance makeInstance(android_app *app, uint64_t *acceptedVersion) {
    const char *exts[] = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME};
    const XrVersion tries[] = {XR_CURRENT_API_VERSION, XR_MAKE_VERSION(1, 0, 34)};

    for (XrVersion v : tries) {
        XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
        androidInfo.applicationVM       = app->activity->vm;
        androidInfo.applicationActivity = app->activity->clazz;

        XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
        ci.next                  = &androidInfo;
        ci.enabledExtensionCount = 1;
        ci.enabledExtensionNames = exts;
        std::strncpy(ci.applicationInfo.applicationName, "vrkey probe",
                     XR_MAX_APPLICATION_NAME_SIZE - 1);
        ci.applicationInfo.applicationVersion = 1;
        std::strncpy(ci.applicationInfo.engineName, "vrkey", XR_MAX_ENGINE_NAME_SIZE - 1);
        ci.applicationInfo.apiVersion = v;

        XrInstance inst = XR_NULL_HANDLE;
        XrResult r = xrCreateInstance(&ci, &inst);
        LOGI("xrCreateInstance(api %d.%d.%d) -> %d",
             (int)XR_VERSION_MAJOR(v), (int)XR_VERSION_MINOR(v), (int)XR_VERSION_PATCH(v), (int)r);
        if (XR_SUCCEEDED(r)) { *acceptedVersion = v; return inst; }
    }
    return XR_NULL_HANDLE;
}

static void probe(android_app *app) {
    LOGI("==== vrkey probe start ====");
    if (!initLoader(app)) return;

    uint32_t n = 0;
    if (XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr)) && n) {
        std::vector<XrExtensionProperties> ext(n, {XR_TYPE_EXTENSION_PROPERTIES});
        xrEnumerateInstanceExtensionProperties(nullptr, n, &n, ext.data());
        LOGI("-- %u instance extensions --", n);
        for (const auto &e : ext)
            LOGI("ext  %-52s v%u", e.extensionName, e.extensionVersion);
    } else {
        LOGE("no instance extensions reported");
    }

    uint64_t api = 0;
    XrInstance inst = makeInstance(app, &api);
    if (inst == XR_NULL_HANDLE) { LOGE("could not create an instance"); return; }

    XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_SUCCEEDED(xrGetInstanceProperties(inst, &ip)))
        LOGI("runtime '%s' version %d.%d.%d", ip.runtimeName,
             (int)XR_VERSION_MAJOR(ip.runtimeVersion),
             (int)XR_VERSION_MINOR(ip.runtimeVersion),
             (int)XR_VERSION_PATCH(ip.runtimeVersion));

    XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId sys = XR_NULL_SYSTEM_ID;
    XrResult r = xrGetSystem(inst, &sgi, &sys);
    if (XR_FAILED(r)) { LOGE("xrGetSystem -> %d", (int)r); xrDestroyInstance(inst); return; }

    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
    if (XR_SUCCEEDED(xrGetSystemProperties(inst, sys, &sp))) {
        LOGI("system '%s' vendor 0x%x", sp.systemName, sp.vendorId);
        LOGI("max swapchain %ux%u, max layers %u",
             sp.graphicsProperties.maxSwapchainImageWidth,
             sp.graphicsProperties.maxSwapchainImageHeight,
             sp.graphicsProperties.maxLayerCount);
        LOGI("tracking: orientation=%d position=%d",
             (int)sp.trackingProperties.orientationTracking,
             (int)sp.trackingProperties.positionTracking);
    }

    n = 0;
    xrEnumerateViewConfigurations(inst, sys, 0, &n, nullptr);
    std::vector<XrViewConfigurationType> cfgs(n);
    if (n) xrEnumerateViewConfigurations(inst, sys, n, &n, cfgs.data());
    for (auto c : cfgs) {
        LOGI("-- view config %s (%d) --", viewCfgName(c), (int)c);

        uint32_t vn = 0;
        xrEnumerateViewConfigurationViews(inst, sys, c, 0, &vn, nullptr);
        std::vector<XrViewConfigurationView> views(vn, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
        if (vn) xrEnumerateViewConfigurationViews(inst, sys, c, vn, &vn, views.data());
        for (uint32_t i = 0; i < vn; i++)
            LOGI("   view %u recommended %ux%u x%u samples, max %ux%u", i,
                 views[i].recommendedImageRectWidth, views[i].recommendedImageRectHeight,
                 views[i].recommendedSwapchainSampleCount,
                 views[i].maxImageRectWidth, views[i].maxImageRectHeight);

        uint32_t bn = 0;
        xrEnumerateEnvironmentBlendModes(inst, sys, c, 0, &bn, nullptr);
        std::vector<XrEnvironmentBlendMode> modes(bn);
        if (bn) xrEnumerateEnvironmentBlendModes(inst, sys, c, bn, &bn, modes.data());
        for (auto m : modes)
            LOGI("   blend mode %s (%d)", blendName(m), (int)m);
        if (bn == 0) LOGE("   no blend modes reported");
    }

    xrDestroyInstance(inst);
    LOGI("==== vrkey probe done ====");
}

extern "C" void android_main(android_app *app) {
    // The probe needs only the JavaVM and the activity, never a window, so it
    // runs before the event loop. Polling first would block in pollOnce(-1).
    probe(app);
    ANativeActivity_finish(app->activity);

    while (!app->destroyRequested) {
        android_poll_source *src = nullptr;
        int events = 0;
        if (ALooper_pollOnce(100, nullptr, &events, (void **)&src) >= 0 && src)
            src->process(app, src);
    }
}

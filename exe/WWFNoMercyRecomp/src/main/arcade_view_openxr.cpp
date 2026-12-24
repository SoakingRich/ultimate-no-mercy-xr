// The picture backend for a headset: OpenXR + Vulkan, for Quest 3 (arm64 Android) and Windows (a PC runtime, Meta XR Simulator).
//
// The display-list reader (arcade_view.cpp) gives every object's world matrix apart from the game's camera, so a match is drawn as a
// small real ring standing in the room: each object's world matrix x where the ring stands x each eye. Only what's inside a box round
// the ring is drawn (clip distances), with the room seen through the headset's cameras (XR_FB_passthrough) everywhere else.
// What the game draws flat (an orthographic matrix: the HUD) goes on a panel over the ring. Outside a match -- menus, entrances --
// the game's whole picture is on that panel, as on a television.
// Vulkan is called directly: both eyes in one multiview pass, 4x MSAA kept in tile memory, resolved into the runtime's picture.
#ifdef __ANDROID__
#include <dlfcn.h>
#include <jni.h>
#define XR_USE_PLATFORM_ANDROID
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "arcade_platform.h"
#include "arcade_view_shared.h"
#include "arcade_view_gpu.h"
#include "arcade_media.h"
#include "arcade_xr.h"
#include "arcade_xr_menu.h"
#include "arcade_xr_doll.h"
#include "arcade_host.h"
extern uint8_t* g_ww_rdram;       // (main.cpp: the game's memory, for the test log)
#include "scene_vs.spv.h"
#include "scene_ps.spv.h"
#include "scene_screen.spv.h"
#include "xr_vs.spv.h"
#include "xr_ps.spv.h"
#include "halo_vs.spv.h"
#include "halo_ps.spv.h"
#include "xr_fix.spv.h"

namespace arcade_view {
namespace {

#define LOGX(...) do { fprintf(stderr, "[xr] " __VA_ARGS__); fputc('\n', stderr); fflush(stderr); } while (0)
static bool xr_ok(XrResult r, const char* what) { if (XR_SUCCEEDED(r)) return true; LOGX("%s failed: %d", what, int(r)); return false; }
static bool vk_ok(VkResult r, const char* what) { if (r == VK_SUCCESS) return true; LOGX("%s failed: %d", what, int(r)); return false; }
static float env_f(const char* k, float d) { const char* e = getenv(k); return e && e[0] ? float(atof(e)) : d; }

// ---- Vulkan's functions -----------------------------------------------------------------------------------------------
#define VK_INST(X) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFeatures) X(vkGetPhysicalDeviceProperties) X(vkGetDeviceProcAddr)
#define VK_DEV(X) X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkCreateImage) X(vkDestroyImage) X(vkCreateImageView) \
    X(vkDestroyImageView) X(vkGetBufferMemoryRequirements) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkMapMemory) \
    X(vkBindBufferMemory) X(vkBindImageMemory) X(vkCreateSampler) X(vkCreateDescriptorSetLayout) X(vkCreateDescriptorPool) \
    X(vkAllocateDescriptorSets) X(vkFreeDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreatePipelineLayout) X(vkCreateShaderModule) \
    X(vkCreateGraphicsPipelines) X(vkCreateRenderPass) X(vkCreateFramebuffer) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) \
    X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkQueueSubmit) \
    X(vkDeviceWaitIdle) X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) \
    X(vkCmdBindDescriptorSets) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdPushConstants) \
    X(vkCmdDrawIndexed) X(vkCmdDraw) X(vkCreateQueryPool) X(vkGetQueryPoolResults) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp)
#define DECL(n) static PFN_##n n;
VK_INST(DECL) VK_DEV(DECL)
#undef DECL
static PFN_vkGetInstanceProcAddr gipa;
static bool load_vulkan() {
#ifdef _WIN32
    if (HMODULE m = LoadLibraryA("vulkan-1.dll")) gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(m, "vkGetInstanceProcAddr")));
#else
    void* m = dlopen("libvulkan.so", RTLD_NOW); if (!m) m = dlopen("libvulkan.so.1", RTLD_NOW);
    if (m) gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(m, "vkGetInstanceProcAddr"));
#endif
    return gipa != nullptr;
}

// ---- what there is of everything --------------------------------------------------------------------------------------
static XrInstance xri = XR_NULL_HANDLE; static XrSystemId sysid; static XrSession ses = XR_NULL_HANDLE; static XrSpace space_local, space_hand[2];
static std::atomic<int> state{ 0 }; static bool running;
static XrEnvironmentBlendMode blend_mode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
static XrPassthroughFB pass = XR_NULL_HANDLE; static XrPassthroughLayerFB pass_layer = XR_NULL_HANDLE; static bool pass_ext, perf_ext;
static VkInstance inst; static VkPhysicalDevice phys; static VkDevice dev; static uint32_t qfam; static VkQueue queue; static VkPhysicalDeviceMemoryProperties mem;
static VkCommandPool cpool; static VkDescriptorPool dpool; static VkDescriptorSetLayout dsl[3]; static VkPipelineLayout playout;
static VkSampler samplers[18]; static VkDescriptorSet sampler_sets[18];
static VkShaderModule sm_flat, sm_xr, sm_ps, sm_xrps, sm_fix, sm_screen, sm_halo, sm_halops; static std::unordered_map<int, VkPipeline> pipes;
static const VkFormat PIC = VK_FORMAT_R8G8B8A8_UNORM, DEPTH = VK_FORMAT_D32_SFLOAT;

struct Buf { VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; uint8_t* p = nullptr; VkDeviceSize cap = 0; };
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags nice = 0) {
    for (int round = nice ? 0 : 1; round < 2; round++) for (uint32_t i = 0; i < mem.memoryTypeCount; i++) {
        const VkMemoryPropertyFlags f = mem.memoryTypes[i].propertyFlags, w = round ? want : want | nice;
        if ((bits >> i & 1u) && (f & w) == w) return i;
    }
    return UINT32_MAX;
}
// textures' memory: cut from blocks (a driver allows only some thousands of allocations)
typedef std::pair<VkDeviceSize, VkDeviceSize> Hole;      // (where, how much)
struct Block { VkDeviceMemory m; VkDeviceSize size; uint32_t type; std::vector<Hole> holes; };
static std::vector<std::unique_ptr<Block>> blocks;
struct Piece { Block* b = nullptr; VkDeviceSize at = 0, n = 0; };
static Piece take(const VkMemoryRequirements& r) {
    const uint32_t type = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); if (type == UINT32_MAX) return {};
    for (int round = 0; round < 2; round++) {
        for (auto& b : blocks) if (b->type == type) for (size_t i = 0; i < b->holes.size(); i++) {
            const Hole h = b->holes[i]; const VkDeviceSize s = (h.first + r.alignment - 1) / r.alignment * r.alignment;
            if (s + r.size > h.first + h.second) continue;
            b->holes.erase(b->holes.begin() + std::ptrdiff_t(i));
            if (s > h.first) b->holes.push_back({ h.first, s - h.first });
            if (s + r.size < h.first + h.second) b->holes.push_back({ s + r.size, h.first + h.second - s - r.size });
            return { b.get(), s, r.size };
        }
        auto b = std::make_unique<Block>(); b->type = type; b->size = std::max<VkDeviceSize>(VkDeviceSize(32) << 20, r.size);
        VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, b->size, type };
        if (!vk_ok(vkAllocateMemory(dev, &ai, nullptr, &b->m), "texture memory")) return {};
        b->holes.push_back({ 0, b->size }); blocks.push_back(std::move(b));
    }
    return {};
}
static void give(const Piece& p) {
    if (!p.b) return;
    auto& h = p.b->holes; h.push_back({ p.at, p.n }); std::sort(h.begin(), h.end());
    std::vector<Hole> o;
    for (const Hole& x : h) { if (!o.empty() && o.back().first + o.back().second == x.first) o.back().second += x.second; else o.push_back(x); }
    h.swap(o);
}
// Textures' descriptor sets: one pool more whenever the ones there are full (how many a pool really gives is up to the driver).
static std::vector<VkDescriptorPool> tex_pools; static std::atomic<int> tex_live{ 0 };
static bool tex_set(VkDescriptorSet& set, VkDescriptorPool& from) {
    VkDescriptorSetAllocateInfo ai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, VK_NULL_HANDLE, 1, &dsl[1] };
    for (size_t i = tex_pools.size(); i-- > 0;) { ai.descriptorPool = tex_pools[i]; if (vkAllocateDescriptorSets(dev, &ai, &set) == VK_SUCCESS) { from = tex_pools[i]; return true; } }
    const VkDescriptorPoolSize ps{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4096 };
    VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 4096, 1, &ps }; VkDescriptorPool p = VK_NULL_HANDLE;
    if (!vk_ok(vkCreateDescriptorPool(dev, &dp, nullptr, &p), "a pool for textures")) return false;
    tex_pools.push_back(p); ai.descriptorPool = p; from = p;
    fprintf(stderr, "[xr] texture pool %zu, with %d textures there\n", tex_pools.size(), tex_live.load());
    if (vk_ok(vkAllocateDescriptorSets(dev, &ai, &set), "a texture's set")) return true;
    set = VK_NULL_HANDLE; return false;
}
struct Gpu {
    VkImage img = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkDescriptorSet set = VK_NULL_HANDLE; VkDescriptorPool pool = VK_NULL_HANDLE; Piece piece; uint32_t w = 0, h = 0, mips = 1; bool made = false;
    ~Gpu() { if (exiting) return; if (set) { vkFreeDescriptorSets(dev, pool, 1, &set); tex_live--; } if (view) vkDestroyImageView(dev, view, nullptr); if (img) vkDestroyImage(dev, img, nullptr); give(piece); }
    static inline std::atomic<bool> exiting{ false };      // (the program's end: the device goes with the program)
};
typedef std::shared_ptr<Gpu> Tex;
static const unsigned SLOTS = 2, RING = 4;
struct Slot { VkCommandBuffer cb; VkFence fence; bool sent = false; Buf up, xf_w, xf_f, draws, view; VkDeviceSize up_off = 0; VkDescriptorSet set_w, set_f; std::vector<Buf> old_bufs; std::vector<Tex> old_tex; };
static VkQueryPool gpu_q = VK_NULL_HANDLE; static float gpu_ns = 0, gpu_ms = 0, sharp = 1;
static Slot slots[SLOTS], *fr; static uint64_t frame_n;
struct Geo { Buf vb, ib; };
static Geo ring[RING]; static int cur_geo = -1;
static std::vector<Tex> srvs; static Tex white, video_tex, native_tex; static uint64_t native_serial; static bool native_has;

struct Target {          // a swap chain of the runtime's, and what a pass needs to draw into it
    XrSwapchain sc = XR_NULL_HANDLE; uint32_t w = 0, h = 0, layers = 1, uw = 0, uh = 0; std::vector<VkFramebuffer> fb;      // (uw, uh: how much of it is drawn and shown)
    VkRenderPass rp = VK_NULL_HANDLE; VkImage ms = VK_NULL_HANDLE, ds = VK_NULL_HANDLE; VkImageView msv = VK_NULL_HANDLE, dsv = VK_NULL_HANDLE;
};
static Target eyes, panel, tron; static Tex tron_tex; static bool tron_live;      // (tron: the Titantron's own picture, drawn from its own camera's part of the lists; tron_live: it has one)

static bool make_buf(Buf& b, VkDeviceSize n, VkBufferUsageFlags use) {
    VkBufferCreateInfo ci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; ci.size = n; ci.usage = use;
    if (!vk_ok(vkCreateBuffer(dev, &ci, nullptr, &b.b), "a buffer")) return false;
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, b.b, &r);
    VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size,
        mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    if (!vk_ok(vkAllocateMemory(dev, &ai, nullptr, &b.m), "buffer memory")) return false;
    vkBindBufferMemory(dev, b.b, b.m, 0); b.cap = n;
    return vk_ok(vkMapMemory(dev, b.m, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&b.p)), "a buffer's map");
}
// (a buffer or a texture the card may still be reading goes when this picture slot comes round again)
static bool grow(Buf& b, VkDeviceSize need, VkBufferUsageFlags use) {
    if (b.b && need <= b.cap) return false;
    if (b.b) { fr->old_bufs.push_back(b); b = Buf{}; }
    make_buf(b, std::max<VkDeviceSize>(need * 2, VkDeviceSize(1) << 18), use); return true;
}
static uint8_t* upload(VkDeviceSize n, VkDeviceSize& off) {
    VkDeviceSize at = (fr->up_off + 15) & ~VkDeviceSize(15);
    if (!fr->up.b || at + n > fr->up.cap) {
        const VkDeviceSize c = std::max<VkDeviceSize>(std::max(fr->up.cap * 2, n * 2), VkDeviceSize(16) << 20);
        if (fr->up.b) { fr->old_bufs.push_back(fr->up); fr->up = Buf{}; }
        make_buf(fr->up, c, VK_BUFFER_USAGE_TRANSFER_SRC_BIT); at = 0;
    }
    fr->up_off = at + n; off = at; return fr->up.p + at;
}
static void barrier(VkImage i, uint32_t mips, VkImageLayout a, VkImageLayout b, VkAccessFlags sa, VkAccessFlags da, VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
    VkImageMemoryBarrier m{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, sa, da, a, b, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, i, { VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1 } };
    vkCmdPipelineBarrier(fr->cb, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &m);
}
static Tex new_tex(uint32_t w, uint32_t h, uint32_t mips, VkImageUsageFlags more = 0) {
    auto g = std::make_shared<Gpu>(); g->w = w; g->h = h; g->mips = mips;
    VkImageCreateInfo ci{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO }; ci.imageType = VK_IMAGE_TYPE_2D; ci.format = PIC; ci.extent = { w, h, 1 }; ci.mipLevels = mips; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | more;
    if (!vk_ok(vkCreateImage(dev, &ci, nullptr, &g->img), "a texture")) return nullptr;
    VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, g->img, &r); g->piece = take(r); if (!g->piece.b) return nullptr;
    vkBindImageMemory(dev, g->img, g->piece.b->m, g->piece.at);
    VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO }; vi.image = g->img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = PIC; vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1 };
    if (!vk_ok(vkCreateImageView(dev, &vi, nullptr, &g->view), "a texture's view")) return nullptr;
    if (!tex_set(g->set, g->pool)) return nullptr;
    tex_live++;
    VkDescriptorImageInfo ii{ VK_NULL_HANDLE, g->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wr{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }; wr.dstSet = g->set; wr.descriptorCount = 1; wr.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; wr.pImageInfo = &ii;
    vkUpdateDescriptorSets(dev, 1, &wr, 0, nullptr);
    return g;
}
static void fill(Gpu& g, const void* rgba) {
    barrier(g.img, g.mips, g.made ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            g.made ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    std::vector<u8> a(static_cast<const u8*>(rgba), static_cast<const u8*>(rgba) + size_t(g.w) * g.h * 4), b; u32 mw = g.w, mh = g.h;
    for (uint32_t m = 0; m < g.mips; m++) {
        VkDeviceSize off; uint8_t* p = upload(VkDeviceSize(mw) * mh * 4, off); std::memcpy(p, a.data(), size_t(mw) * mh * 4);
        VkBufferImageCopy c{}; c.bufferOffset = off; c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1 }; c.imageExtent = { mw, mh, 1 };
        vkCmdCopyBufferToImage(fr->cb, fr->up.b, g.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        if (m + 1 < g.mips) {
            const u32 nw = std::max<u32>(mw >> 1, 1), nh = std::max<u32>(mh >> 1, 1); b.resize(size_t(nw) * nh * 4);
            for (u32 y = 0; y < nh; y++) for (u32 x = 0; x < nw; x++) {
                const u32 x0 = std::min(x * 2, mw - 1), x1 = std::min(x * 2 + 1, mw - 1), y0 = std::min(y * 2, mh - 1), y1 = std::min(y * 2 + 1, mh - 1);
                for (int k = 0; k < 4; k++) b[(size_t(y) * nw + x) * 4 + k] = u8((a[(size_t(y0) * mw + x0) * 4 + k] + a[(size_t(y0) * mw + x1) * 4 + k] + a[(size_t(y1) * mw + x0) * 4 + k] + a[(size_t(y1) * mw + x1) * 4 + k] + 2) / 4);
            }
            a.swap(b); mw = nw; mh = nh;
        }
    }
    barrier(g.img, g.mips, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    g.made = true;
}
static Tex make_tex(u32 w, u32 h, const void* rgba, bool mipmapped = true) {
    uint32_t mips = 1; if (mipmapped) for (u32 m = std::max(w, h); m > 1; m >>= 1) mips++;
    Tex t = new_tex(w, h, mips); if (t) fill(*t, rgba); return t;
}

// ---- starting ---------------------------------------------------------------------------------------------------------
template <class F> static F xrf(const char* name) { PFN_xrVoidFunction f = nullptr; xrGetInstanceProcAddr(xri, name, &f); return reinterpret_cast<F>(f); }
static bool start_xr() {
    const void* next = nullptr;
#ifdef __ANDROID__
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv()); JavaVM* vm = nullptr; env->GetJavaVM(&vm);
    static jobject activity = env->NewGlobalRef(static_cast<jobject>(SDL_AndroidGetActivity()));
    PFN_xrInitializeLoaderKHR init = nullptr; xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", reinterpret_cast<PFN_xrVoidFunction*>(&init));
    XrLoaderInitInfoAndroidKHR li{ XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR, nullptr, vm, activity }; if (init) init(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&li));
    XrInstanceCreateInfoAndroidKHR ac{ XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR, nullptr, vm, activity }; next = &ac;
#endif
    uint32_t n = 0; if (!xr_ok(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr), "the runtime's extensions")) return false;
    std::vector<XrExtensionProperties> ex(n, { XR_TYPE_EXTENSION_PROPERTIES }); xrEnumerateInstanceExtensionProperties(nullptr, n, &n, ex.data());
    auto has = [&](const char* e) { for (auto& x : ex) if (!std::strcmp(x.extensionName, e)) return true; return false; };
    if (!has(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME)) { LOGX("the runtime has no XR_KHR_vulkan_enable2"); return false; }
    std::vector<const char*> on{ XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME };
    if (has(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME)) { on.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME); perf_ext = true; }
    if (has(XR_FB_PASSTHROUGH_EXTENSION_NAME)) { on.push_back(XR_FB_PASSTHROUGH_EXTENSION_NAME); pass_ext = true; }
#ifdef __ANDROID__
    on.push_back(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
#endif
    XrInstanceCreateInfo ci{ XR_TYPE_INSTANCE_CREATE_INFO, next }; std::strcpy(ci.applicationInfo.applicationName, "Ultimate No Mercy XR"); std::strcpy(ci.applicationInfo.engineName, "UNM native");
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0; ci.enabledExtensionCount = uint32_t(on.size()); ci.enabledExtensionNames = on.data();
    if (!xr_ok(xrCreateInstance(&ci, &xri), "xrCreateInstance")) return false;
    XrInstanceProperties ip{ XR_TYPE_INSTANCE_PROPERTIES }; xrGetInstanceProperties(xri, &ip); LOGX("runtime: %s", ip.runtimeName);
    XrSystemGetInfo si{ XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY };
    for (int i = 0;; i++) {      // (a PC runtime may wait for its headset)
        const XrResult r = xrGetSystem(xri, &si, &sysid); if (XR_SUCCEEDED(r)) break;
        if (r != XR_ERROR_FORM_FACTOR_UNAVAILABLE || i > 60) return xr_ok(r, "xrGetSystem");
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    uint32_t nb = 0; xrEnumerateEnvironmentBlendModes(xri, sysid, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &nb, nullptr);
    std::vector<XrEnvironmentBlendMode> bm(nb); xrEnumerateEnvironmentBlendModes(xri, sysid, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, nb, &nb, bm.data());
    if (nb) blend_mode = bm[0];
    if (!pass_ext) for (auto b : bm) if (b == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) blend_mode = b;
    return true;
}
static bool start_vk() {
    if (!load_vulkan()) { LOGX("no Vulkan"); return false; }
    auto reqs = xrf<PFN_xrGetVulkanGraphicsRequirements2KHR>("xrGetVulkanGraphicsRequirements2KHR"); XrGraphicsRequirementsVulkan2KHR rq{ XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR };
    if (!reqs || !xr_ok(reqs(xri, sysid, &rq), "the Vulkan requirements")) return false;
    VkApplicationInfo ai{ VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "Ultimate No Mercy XR", 1, "UNM", 1, VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ic{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO }; ic.pApplicationInfo = &ai;
    XrVulkanInstanceCreateInfoKHR xi{ XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR }; xi.systemId = sysid; xi.pfnGetInstanceProcAddr = gipa; xi.vulkanCreateInfo = &ic; VkResult vr = VK_SUCCESS;
    if (!xr_ok(xrf<PFN_xrCreateVulkanInstanceKHR>("xrCreateVulkanInstanceKHR")(xri, &xi, &inst, &vr), "the Vulkan instance") || !vk_ok(vr, "the Vulkan instance")) return false;
#define GET(n) n = reinterpret_cast<PFN_##n>(gipa(inst, #n)); if (!n) { LOGX("no %s", #n); return false; }
    VK_INST(GET)
#undef GET
    XrVulkanGraphicsDeviceGetInfoKHR gi{ XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR }; gi.systemId = sysid; gi.vulkanInstance = inst;
    if (!xr_ok(xrf<PFN_xrGetVulkanGraphicsDevice2KHR>("xrGetVulkanGraphicsDevice2KHR")(xri, &gi, &phys), "the graphics device")) return false;
    vkGetPhysicalDeviceMemoryProperties(phys, &mem);
    { VkPhysicalDeviceProperties pp{}; vkGetPhysicalDeviceProperties(phys, &pp); gpu_ns = pp.limits.timestampPeriod;
      XrSystemProperties sp{ XR_TYPE_SYSTEM_PROPERTIES }; xrGetSystemProperties(xri, sysid, &sp); static const bool as_q2 = getenv("NM_XR_QUEST2") != nullptr; const bool q2 = as_q2 || std::strstr(pp.deviceName, "650");      // (Quest 2: Adreno 650, about half as fast. It starts less sharp, and sharp_step finds what it can do)
      if (q2) sharp = 0.75f; LOGX("headset: %s, graphics: %s%s", sp.systemName, pp.deviceName, q2 ? " (as a Quest 2: starts less sharp)" : ""); }
    uint32_t n = 0; vkGetPhysicalDeviceQueueFamilyProperties(phys, &n, nullptr); std::vector<VkQueueFamilyProperties> qf(n); vkGetPhysicalDeviceQueueFamilyProperties(phys, &n, qf.data());
    for (qfam = 0; qfam < n && !(qf[qfam].queueFlags & VK_QUEUE_GRAPHICS_BIT); qfam++) {}
    VkPhysicalDeviceFeatures have{}, want{}; vkGetPhysicalDeviceFeatures(phys, &have); want.shaderClipDistance = have.shaderClipDistance;
    if (!have.shaderClipDistance) LOGX("no clip distances: the arena can't be cut off");
    VkPhysicalDeviceMultiviewFeatures mv{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES }; mv.multiview = VK_TRUE;
    const float one = 1.0f; VkDeviceQueueCreateInfo qc{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, qfam, 1, &one };
    VkDeviceCreateInfo dc{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &mv }; dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &qc; dc.pEnabledFeatures = &want;
    XrVulkanDeviceCreateInfoKHR xd{ XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR }; xd.systemId = sysid; xd.pfnGetInstanceProcAddr = gipa; xd.vulkanPhysicalDevice = phys; xd.vulkanCreateInfo = &dc;
    if (!xr_ok(xrf<PFN_xrCreateVulkanDeviceKHR>("xrCreateVulkanDeviceKHR")(xri, &xd, &dev, &vr), "the Vulkan device") || !vk_ok(vr, "the Vulkan device")) return false;
#define GET(n) n = reinterpret_cast<PFN_##n>(vkGetDeviceProcAddr(dev, #n)); if (!n) { LOGX("no %s", #n); return false; }
    VK_DEV(GET)
#undef GET
    vkGetDeviceQueue(dev, qfam, 0, &queue);
    return true;
}
static VkShaderModule shader(const void* p, size_t n) {
    VkShaderModuleCreateInfo c{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, n, static_cast<const uint32_t*>(p) };
    VkShaderModule m = VK_NULL_HANDLE; vk_ok(vkCreateShaderModule(dev, &c, nullptr, &m), "a shader"); return m;
}
static bool new_set(int which, VkDescriptorSet& s) {
    VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dpool, 1, &dsl[which] }; return vk_ok(vkAllocateDescriptorSets(dev, &da, &s), "a descriptor set");
}
static bool start_objects() {
    VkCommandPoolCreateInfo pc{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qfam };
    if (!vk_ok(vkCreateCommandPool(dev, &pc, nullptr, &cpool), "the command pool")) return false;
    const VkDescriptorPoolSize ps[] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 32 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 32 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64 } };
    VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 128, 3, ps };
    if (!vk_ok(vkCreateDescriptorPool(dev, &dp, nullptr, &dpool), "the descriptor pool")) return false;
    const VkShaderStageFlags both = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    const VkDescriptorSetLayoutBinding b0[] = { { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr }, { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, both, nullptr } },
        b1[] = { { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr } }, b2[] = { { 0, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr } };
    const VkDescriptorSetLayoutCreateInfo lc[] = { { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, b0 }, { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, b1 }, { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, b2 } };
    for (int i = 0; i < 3; i++) if (!vk_ok(vkCreateDescriptorSetLayout(dev, &lc[i], nullptr, &dsl[i]), "a set layout")) return false;
    const VkPushConstantRange pr{ both, 0, 48 }; VkPipelineLayoutCreateInfo plc{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 3, dsl, 1, &pr };
    if (!vk_ok(vkCreatePipelineLayout(dev, &plc, nullptr, &playout), "the pipeline layout")) return false;
    sm_halo = shader(spv_halo_vs, spv_halo_vs_size); sm_halops = shader(spv_halo_ps, spv_halo_ps_size); sm_flat = shader(spv_scene_vs, spv_scene_vs_size); sm_xr = shader(spv_xr_vs, spv_xr_vs_size); sm_ps = shader(spv_scene_ps, spv_scene_ps_size); sm_xrps = shader(spv_xr_ps, spv_xr_ps_size); sm_fix = shader(spv_xr_fix, spv_xr_fix_size); sm_screen = shader(spv_scene_screen, spv_scene_screen_size);
    static const VkSamplerAddressMode AM[3] = { VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
    for (int pt = 0; pt < 2; pt++) for (int a = 0; a < 3; a++) for (int c = 0; c < 3; c++) {
        const int i = pt * 9 + a * 3 + c; VkSamplerCreateInfo sc{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        sc.magFilter = sc.minFilter = pt ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; sc.mipmapMode = pt ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sc.addressModeU = AM[a]; sc.addressModeV = AM[c]; sc.addressModeW = AM[0]; sc.maxLod = VK_LOD_CLAMP_NONE;
        if (!vk_ok(vkCreateSampler(dev, &sc, nullptr, &samplers[i]), "a sampler") || !new_set(2, sampler_sets[i])) return false;
        VkDescriptorImageInfo ii{ samplers[i], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED }; VkWriteDescriptorSet wr{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        wr.dstSet = sampler_sets[i]; wr.descriptorCount = 1; wr.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER; wr.pImageInfo = &ii; vkUpdateDescriptorSets(dev, 1, &wr, 0, nullptr);
    }
    if (gpu_ns > 0) { VkQueryPoolCreateInfo qp{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO }; qp.queryType = VK_QUERY_TYPE_TIMESTAMP; qp.queryCount = uint32_t(SLOTS) * 2; if (!vk_ok(vkCreateQueryPool(dev, &qp, nullptr, &gpu_q), "the graphics clock")) gpu_q = VK_NULL_HANDLE; }
    for (auto& s : slots) {
        VkCommandBufferAllocateInfo ca{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, cpool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkFenceCreateInfo fc{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        if (!vk_ok(vkAllocateCommandBuffers(dev, &ca, &s.cb), "a command buffer") || !vk_ok(vkCreateFence(dev, &fc, nullptr, &s.fence), "a fence") || !new_set(0, s.set_w) || !new_set(0, s.set_f)) return false;
    }
    return true;
}
static VkImageView view_of(VkImage i, VkFormat f, VkImageAspectFlags asp, uint32_t layers) {
    VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO }; vi.image = i; vi.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; vi.format = f; vi.subresourceRange = { asp, 0, 1, 0, layers };
    VkImageView v = VK_NULL_HANDLE; vk_ok(vkCreateImageView(dev, &vi, nullptr, &v), "a target's view"); return v;
}
static VkImage tile_image(const Target& t, VkFormat f, VkImageUsageFlags use) {
    VkImageCreateInfo ci{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO }; ci.imageType = VK_IMAGE_TYPE_2D; ci.format = f; ci.extent = { t.w, t.h, 1 }; ci.mipLevels = 1; ci.arrayLayers = t.layers;
    ci.samples = VK_SAMPLE_COUNT_4_BIT; ci.usage = use | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    VkImage i = VK_NULL_HANDLE; if (!vk_ok(vkCreateImage(dev, &ci, nullptr, &i), "a target")) return VK_NULL_HANDLE;
    VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, i, &r);
    uint32_t ty = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT); if (ty == UINT32_MAX) ty = mem_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, ty }; VkDeviceMemory m = VK_NULL_HANDLE;
    if (!vk_ok(vkAllocateMemory(dev, &ai, nullptr, &m), "a target's memory")) return VK_NULL_HANDLE;
    vkBindImageMemory(dev, i, m, 0); return i;
}
static bool make_pass(Target& t, const std::vector<VkImage>& imgs, bool own) {      // (own: a picture of ours, read by the shaders next)
    const uint32_t w = t.w, h = t.h, layers = t.layers;
    VkAttachmentDescription at[3]{};
    for (auto& a : at) {
        a.format = PIC; a.samples = VK_SAMPLE_COUNT_4_BIT; a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; a.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE; a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    at[1].format = DEPTH; at[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    at[2].samples = VK_SAMPLE_COUNT_1_BIT; at[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; at[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE; if (own) at[2].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkAttachmentReference c{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }, d{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL }, r{ 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp{}; sp.colorAttachmentCount = 1; sp.pColorAttachments = &c; sp.pResolveAttachments = &r; sp.pDepthStencilAttachment = &d;
    const VkPipelineStageFlags st = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags wr = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkSubpassDependency dep{ VK_SUBPASS_EXTERNAL, 0, st, st, wr, wr | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT, 0 };
    const uint32_t mask = 3u; VkRenderPassMultiviewCreateInfo mv{ VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO }; mv.subpassCount = 1; mv.pViewMasks = &mask; mv.correlationMaskCount = 1; mv.pCorrelationMasks = &mask;
    VkRenderPassCreateInfo rc{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, layers > 1 ? &mv : nullptr, 0, 3, at, 1, &sp, 1, &dep };
    if (!vk_ok(vkCreateRenderPass(dev, &rc, nullptr, &t.rp), "a render pass")) return false;
    t.ms = tile_image(t, PIC, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT); t.ds = tile_image(t, DEPTH, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT); if (!t.ms || !t.ds) return false;
    t.msv = view_of(t.ms, PIC, VK_IMAGE_ASPECT_COLOR_BIT, layers); t.dsv = view_of(t.ds, DEPTH, VK_IMAGE_ASPECT_DEPTH_BIT, layers);
    for (VkImage im : imgs) {
        const VkImageView av[3] = { t.msv, t.dsv, view_of(im, PIC, VK_IMAGE_ASPECT_COLOR_BIT, layers) };
        VkFramebufferCreateInfo fc{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, t.rp, 3, av, w, h, 1 }; VkFramebuffer f = VK_NULL_HANDLE;
        if (!vk_ok(vkCreateFramebuffer(dev, &fc, nullptr, &f), "a framebuffer")) return false;
        t.fb.push_back(f);
    }
    return true;
}
static bool make_target(Target& t, uint32_t w, uint32_t h, uint32_t layers) {
    t.w = t.uw = w; t.h = t.uh = h; t.layers = layers;
    uint32_t n = 0; xrEnumerateSwapchainFormats(ses, 0, &n, nullptr); std::vector<int64_t> fm(n); xrEnumerateSwapchainFormats(ses, n, &n, fm.data());
    // (the game's colours are as a television takes them: an sRGB picture for the runtime, written through a plain view of it)
    bool srgb = false; for (int64_t f : fm) srgb |= f == VK_FORMAT_R8G8B8A8_SRGB;
    XrSwapchainCreateInfo ci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | (srgb ? XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT : 0);
    ci.format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : PIC; ci.sampleCount = 1; ci.width = w; ci.height = h; ci.faceCount = 1; ci.arraySize = layers; ci.mipCount = 1;
    if (!xr_ok(xrCreateSwapchain(ses, &ci, &t.sc), "a swap chain")) return false;
    xrEnumerateSwapchainImages(t.sc, 0, &n, nullptr); std::vector<XrSwapchainImageVulkan2KHR> imgs(n, { XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR });
    if (!xr_ok(xrEnumerateSwapchainImages(t.sc, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(imgs.data())), "a swap chain's pictures")) return false;
    std::vector<VkImage> raw; for (auto& im : imgs) raw.push_back(im.image);
    return make_pass(t, raw, false);
}
static bool make_tron() {
    tron.w = tron.uw = 512; tron.h = tron.uh = 256; tron.layers = 1; tron_tex = new_tex(512, 256, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT); return tron_tex && make_pass(tron, { tron_tex->img }, true);
}
static VkPipeline build_pipe(bool xr, bool screen, int zmode, int cull, const int* comb, bool halo = false) {      // (comb: for that way of mixing colours only, see ps_fix. Any thread)
    VkSpecializationMapEntry me[16]; for (uint32_t i = 0; i < 16; i++) me[i] = { i, i * 4, 4 }; const VkSpecializationInfo sp{ 16, me, 64, comb };
    const VkPipelineShaderStageCreateInfo st[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, halo ? sm_halo : xr ? sm_xr : sm_flat, halo ? "vs_halo" : xr ? "vs_xr" : "vs", nullptr },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, halo ? sm_halops : screen ? sm_screen : comb ? sm_fix : xr ? sm_xrps : sm_ps, halo ? "ps_halo" : screen ? "ps_screen" : comb ? "ps_fix" : xr ? "ps_xr" : "ps", comb ? &sp : nullptr } };
    const VkVertexInputBindingDescription vb{ 0, sizeof(V), VK_VERTEX_INPUT_RATE_VERTEX };
    const VkVertexInputAttributeDescription va[5] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12 }, { 2, 0, VK_FORMAT_R32G32_SFLOAT, 24 }, { 3, 0, VK_FORMAT_R8G8B8A8_UNORM, 32 }, { 4, 0, VK_FORMAT_R32_UINT, 36 } };
    VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, halo ? 0u : 1u, &vb, halo ? 0u : 5u, va };
    VkPipelineInputAssemblyStateCreateInfo ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE };
    VkPipelineViewportStateCreateInfo vp{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr };
    VkPipelineRasterizationStateCreateInfo rs{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO }; rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = cull == 1 ? VK_CULL_MODE_BACK_BIT : cull == 2 ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1;
    if (const int lv = zmode >> 2) { rs.depthBiasEnable = VK_TRUE; rs.depthBiasConstantFactor = -16.0f * float(lv); rs.depthBiasSlopeFactor = -1.0f * float(lv); }
    VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO }; ms.rasterizationSamples = VK_SAMPLE_COUNT_4_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO }; ds.depthTestEnable = (zmode & 3) != 0; ds.depthWriteEnable = (zmode & 3) != 0 && (zmode & 3) != 3; ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    // (alpha adds up too -- the desktop's doesn't -- so what's left of the room behind a see-through thing is right; the colour comes out premultiplied)
    const VkPipelineColorBlendAttachmentState ba{ VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 15 };
    VkPipelineColorBlendStateCreateInfo cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO }; cb.attachmentCount = 1; cb.pAttachments = &ba;
    const VkDynamicState dy[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR }; VkPipelineDynamicStateCreateInfo dn{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dy };
    VkGraphicsPipelineCreateInfo gp{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO }; gp.stageCount = 2; gp.pStages = st; gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
    gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cb; gp.pDynamicState = &dn; gp.layout = playout; gp.renderPass = xr ? eyes.rp : panel.rp;
    VkPipeline p = VK_NULL_HANDLE; vk_ok(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, nullptr, &p), "a pipeline"); return p;
}
static VkPipeline pipe(bool xr, bool screen, int zmode, int cull) {
    const int key = int(xr) | int(screen) << 1 | cull << 2 | zmode << 4; auto it = pipes.find(key); if (it != pipes.end()) return it->second; return pipes[key] = build_pipe(xr, screen, zmode, cull, nullptr);
}
// The arena's own pipelines, one for each way of mixing colours it uses, made on a thread of their own: the general one draws till each is ready.
struct Fixed { std::array<int, 16> comb; int zmode, cull; std::atomic<VkPipeline> p{ VK_NULL_HANDLE }; };
static std::map<std::array<int, 18>, std::unique_ptr<Fixed>> fixed_; static std::vector<Fixed*> fix_todo; static std::mutex fix_mtx; static std::condition_variable fix_cv; static std::atomic<int> fix_ready{ 0 };
static void fix_thread() {
    for (;;) { Fixed* x; { std::unique_lock<std::mutex> l(fix_mtx); fix_cv.wait(l, [] { return !fix_todo.empty(); }); x = fix_todo.front(); fix_todo.erase(fix_todo.begin()); }
        x->p = build_pipe(true, false, x->zmode, x->cull, x->comb.data()); fix_ready++; }
}
static VkPipeline fixed_pipe(const Draw& d) {
    static const int off = int(env_f("NM_XR_GENERAL", 0)); if (off == 1 || (off == 2 && (SDL_GetTicks() / 4000 & 1))) return pipe(true, false, d.zmode, d.cull);
    static Fixed* last; if (!last || last->zmode != d.zmode || last->cull != d.cull || std::memcmp(last->comb.data(), d.cb.comb, 64)) {
        std::array<int, 18> k; std::memcpy(k.data(), d.cb.comb, 64); k[16] = d.zmode; k[17] = d.cull; auto& e = fixed_[k];
        if (!e) { static bool once = (std::thread(fix_thread).detach(), true); (void)once; e = std::make_unique<Fixed>(); std::memcpy(e->comb.data(), d.cb.comb, 64); e->zmode = d.zmode; e->cull = d.cull; { std::lock_guard<std::mutex> l(fix_mtx); fix_todo.push_back(e.get()); } fix_cv.notify_one(); }
        last = e.get();
    }
    const VkPipeline p = last->p; return p ? p : pipe(true, false, d.zmode, d.cull);
}
namespace menu = arcade_xr_menu;
// How long the graphics took for a picture, and the sharpness that keeps within the headset's time for one ("Keep it smooth").
static void gpu_time(int slot) {      // (slot: just waited for)
    uint64_t t[2]{}; if (!gpu_q || vkGetQueryPoolResults(dev, gpu_q, uint32_t(slot) * 2, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) != VK_SUCCESS || t[1] <= t[0]) return;
    static const float slow = env_f("NM_XR_SLOW", 1);      // (a test: as if the graphics were that many times slower)
    const float ms = float(double(t[1] - t[0]) * gpu_ns / 1e6) * slow; if (ms < 200) gpu_ms += (ms - gpu_ms) * 0.15f;
}
static void sharp_step(bool world, float refresh, double now) {
    static double next; if (!menu::set.smooth || !gpu_q) { sharp = 1; return; } if (!world || now < next) return; next = now + 400;
    if (gpu_ms > refresh * 0.86f || gpu_ms < refresh * 0.62f) { const float want = sharp * std::sqrt(refresh * 0.74f / std::max(gpu_ms, 0.5f)); sharp = std::min(1.0f, std::max(0.6f / std::max(0.6f, menu::picture_scale()), sharp + std::min(0.05f, std::max(-0.12f, want - sharp)))); }
}

// (measured, NM_XR_PROBE: the barricades stand 540 to each side of 0, the crowd's first row 570 to 640, its second from 690 on: the box ends between them)
namespace menu = arcade_xr_menu;
struct Head { float x = 0, y = 0, z = 0, fx = 0, fz = -1; };      // (the player's head, and which way it looks over the floor)
static bool life() { return menu::set.view != menu::TABLE; }
constexpr float LIFE = 0.0109f;      // (metres per game unit: the mat, 90 up, stands a metre from the floor)
static float place_p[3] = { 0, -0.45f, -0.8f }, place_yaw = 0, place_s = 0.00075f;      // (metres from where the player started; metres per game unit)

// ---- the controllers --------------------------------------------------------------------------------------------------
static XrActionSet aset; static XrPath hand_path[2];
enum { A_STICK, A_TRIGGER, A_GRIP, A_POSE, A_LOWER, A_UPPER, A_MENU, A_CLICK, A_BUZZ, A_N }; static XrAction act[A_N];
static std::mutex pad_mtx; static ArcadeXrPad pad_now{};
static bool start_input() {
    XrActionSetCreateInfo sc{ XR_TYPE_ACTION_SET_CREATE_INFO }; std::strcpy(sc.actionSetName, "game"); std::strcpy(sc.localizedActionSetName, "Game");
    if (!xr_ok(xrCreateActionSet(xri, &sc, &aset), "the action set")) return false;
    xrStringToPath(xri, "/user/hand/left", &hand_path[0]); xrStringToPath(xri, "/user/hand/right", &hand_path[1]);
    static const struct { const char *id, *name; XrActionType t; const char *l, *r; } D[A_N] = {
        { "stick", "Stick", XR_ACTION_TYPE_VECTOR2F_INPUT, "/input/thumbstick", "/input/thumbstick" }, { "trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT, "/input/trigger/value", "/input/trigger/value" },
        { "grip", "Grip", XR_ACTION_TYPE_FLOAT_INPUT, "/input/squeeze/value", "/input/squeeze/value" }, { "hand", "Hand", XR_ACTION_TYPE_POSE_INPUT, "/input/grip/pose", "/input/grip/pose" },
        { "lower", "A or X", XR_ACTION_TYPE_BOOLEAN_INPUT, "/input/x/click", "/input/a/click" }, { "upper", "B or Y", XR_ACTION_TYPE_BOOLEAN_INPUT, "/input/y/click", "/input/b/click" },
        { "menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, "/input/menu/click", nullptr },
        { "click", "Stick pressed", XR_ACTION_TYPE_BOOLEAN_INPUT, "/input/thumbstick/click", "/input/thumbstick/click" }, { "buzz", "Vibration", XR_ACTION_TYPE_VIBRATION_OUTPUT, "/output/haptic", "/output/haptic" } };
    std::vector<XrActionSuggestedBinding> sb;
    for (int i = 0; i < A_N; i++) {
        XrActionCreateInfo c{ XR_TYPE_ACTION_CREATE_INFO }; std::strcpy(c.actionName, D[i].id); std::strcpy(c.localizedActionName, D[i].name); c.actionType = D[i].t; c.countSubactionPaths = 2; c.subactionPaths = hand_path;
        if (!xr_ok(xrCreateAction(aset, &c, &act[i]), D[i].id)) return false;
        for (int h = 0; h < 2; h++) if (const char* p = h ? D[i].r : D[i].l) { XrPath x; xrStringToPath(xri, (std::string(h ? "/user/hand/right" : "/user/hand/left") + p).c_str(), &x); sb.push_back({ act[i], x }); }
    }
    XrPath prof; xrStringToPath(xri, "/interaction_profiles/oculus/touch_controller", &prof);
    XrInteractionProfileSuggestedBinding s{ XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING, nullptr, prof, uint32_t(sb.size()), sb.data() }; if (!xr_ok(xrSuggestInteractionProfileBindings(xri, &s), "the Touch bindings")) return false;
    XrSessionActionSetsAttachInfo at{ XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, nullptr, 1, &aset }; if (!xr_ok(xrAttachSessionActionSets(ses, &at), "attaching the actions")) return false;
    for (int h = 0; h < 2; h++) { XrActionSpaceCreateInfo c{ XR_TYPE_ACTION_SPACE_CREATE_INFO, nullptr, act[A_POSE], hand_path[h], { { 0, 0, 0, 1 }, { 0, 0, 0 } } }; if (!xr_ok(xrCreateActionSpace(ses, &c, &space_hand[h]), "a hand's space")) return false; }
    return true;
}
struct Hands { XrVector2f stick[2]{}; float trigger[2]{}, grip[2]{}; bool lower[2]{}, upper[2]{}, menu = false, seen[2]{}, click[2]{}; XrPosef pose[2]{}; };
static Hands read_hands(XrTime t) {
    Hands h; XrActiveActionSet as{ aset, XR_NULL_PATH }; XrActionsSyncInfo si{ XR_TYPE_ACTIONS_SYNC_INFO, nullptr, 1, &as }; if (xrSyncActions(ses, &si) != XR_SUCCESS) return h;
    for (int i = 0; i < 2; i++) {
        auto gi = [&](int a) { return XrActionStateGetInfo{ XR_TYPE_ACTION_STATE_GET_INFO, nullptr, act[a], hand_path[i] }; };
        auto b = [&](int a) { const auto g = gi(a); XrActionStateBoolean s{ XR_TYPE_ACTION_STATE_BOOLEAN }; xrGetActionStateBoolean(ses, &g, &s); return s.isActive && s.currentState; };
        auto f = [&](int a) { const auto g = gi(a); XrActionStateFloat s{ XR_TYPE_ACTION_STATE_FLOAT }; xrGetActionStateFloat(ses, &g, &s); return s.isActive ? s.currentState : 0.0f; };
        { const auto g = gi(A_STICK); XrActionStateVector2f s{ XR_TYPE_ACTION_STATE_VECTOR2F }; xrGetActionStateVector2f(ses, &g, &s); if (s.isActive) h.stick[i] = s.currentState; }
        h.trigger[i] = f(A_TRIGGER); h.grip[i] = f(A_GRIP); h.lower[i] = b(A_LOWER); h.upper[i] = b(A_UPPER); h.click[i] = b(A_CLICK); if (!i) h.menu = b(A_MENU);
        XrSpaceLocation l{ XR_TYPE_SPACE_LOCATION };
        if (XR_SUCCEEDED(xrLocateSpace(space_hand[i], space_local, t, &l)) && (l.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) { h.seen[i] = true; h.pose[i] = l.pose; }
    }
    return h;
}
// What each does goes by the game's factory pad (arcade_pads.cpp, the log's "[pads] controllers"): Left stick: walk; with X held, the
// N64's analog stick (taunts). A, B: A, B. Right stick: the C buttons (down: run, up: in and out of the ring). Left trigger: L, right
// trigger: R, left grip: Z. Y: SPECIAL. Menu: Start. (Right grip: carries the ring; both: turn and size it.)
// The game takes the cross as its own camera sees the ring, and that camera goes round it; the player sees it from where they stand.
// So in a match the stick is turned by the angle between the two.
static void turn_stick(XrVector2f& s, const Cam& cam, const Head& head) {
    float fx = place_p[0] - head.x, fz = place_p[2] - head.z; if (life()) { fx = head.fx; fz = head.fz; } const float n = std::sqrt(fx * fx + fz * fz); if (n < 0.05f || !cam.valid) return;      // (life-size: ahead is where the player looks)
    fx /= n; fz /= n;      // (from the player to the ring, in the room; to its right: -fz, fx)
    const float wx = s.x * -fz + s.y * fx, wz = s.x * fx + s.y * fz, c = std::cos(place_yaw), q = std::sin(place_yaw);
    const float gx = wx * c - wz * q, gz = wx * q + wz * c;      // (in the game's world: place_matrix's turn undone)
    float rx = cam.vp[0], rz = cam.vp[8], dx = cam.vp[3], dz = cam.vp[11]; const float a = std::sqrt(rx * rx + rz * rz), b = std::sqrt(dx * dx + dz * dz); if (a < 1e-6f || b < 1e-6f) return;
    s.x = (gx * rx + gz * rz) / a; s.y = (gx * dx + gz * dz) / b;
}
static void pad_from(const Hands& h, bool moving) {
    ArcadeXrPad p{}; p.connected = true; auto ax = [](float v) { return int16_t(std::max(-1.0f, std::min(1.0f, v)) * 32767.0f); };
    if (h.lower[0]) { p.axis[SDL_CONTROLLER_AXIS_RIGHTX] = ax(h.stick[0].x); p.axis[SDL_CONTROLLER_AXIS_RIGHTY] = ax(-h.stick[0].y); }
    else {
        p.button[SDL_CONTROLLER_BUTTON_DPAD_LEFT] = h.stick[0].x < -0.4f; p.button[SDL_CONTROLLER_BUTTON_DPAD_RIGHT] = h.stick[0].x > 0.4f;
        p.button[SDL_CONTROLLER_BUTTON_DPAD_UP] = h.stick[0].y > 0.4f; p.button[SDL_CONTROLLER_BUTTON_DPAD_DOWN] = h.stick[0].y < -0.4f;
    }
    const XrVector2f c = h.stick[1]; const bool tall = std::fabs(c.y) > std::fabs(c.x);      // (one C button at a time)
    p.button[SDL_CONTROLLER_BUTTON_Y] = tall && c.y > 0.5f; p.button[SDL_CONTROLLER_BUTTON_B] = tall && c.y < -0.5f;
    p.button[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = !tall && c.x < -0.5f; p.button[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = !tall && c.x > 0.5f;
    p.button[SDL_CONTROLLER_BUTTON_A] = h.lower[1]; p.button[SDL_CONTROLLER_BUTTON_X] = h.upper[1]; p.button[SDL_CONTROLLER_BUTTON_START] = h.menu;
    p.button[SDL_CONTROLLER_BUTTON_LEFTSTICK] = !moving && h.grip[0] > 0.6f; p.button[SDL_CONTROLLER_BUTTON_RIGHTSTICK] = h.upper[0];
    p.axis[SDL_CONTROLLER_AXIS_TRIGGERLEFT] = ax(h.trigger[0]); p.axis[SDL_CONTROLLER_AXIS_TRIGGERRIGHT] = ax(h.trigger[1]);
    std::lock_guard<std::mutex> l(pad_mtx); pad_now = p;
}

// ---- where the ring stands --------------------------------------------------------------------------------------------
static float box_lo[3], box_hi[3], ring_c[3];       // (game units)
static std::atomic<bool> tabletop{ false };
static float table_p[3], table_yaw, table_s; static XrSpace space_stage = XR_NULL_HANDLE; static bool env_place;
static void to_table() { std::memcpy(place_p, table_p, 12); place_yaw = table_yaw; place_s = table_s; }
static void place_init() {
    for (const char* k : { "NM_XR_X", "NM_XR_Y", "NM_XR_Z", "NM_XR_SCALE", "NM_XR_YAW" }) env_place |= getenv(k) != nullptr;
    table_p[0] = env_f("NM_XR_X", place_p[0]); table_p[1] = env_f("NM_XR_Y", place_p[1]); table_p[2] = env_f("NM_XR_Z", place_p[2]);
    table_s = env_f("NM_XR_SCALE", place_s); table_yaw = env_f("NM_XR_YAW", 0) * 0.0174533f; to_table();
    ring_c[0] = env_f("NM_XR_CX", 0); ring_c[1] = env_f("NM_XR_CY", 0); ring_c[2] = env_f("NM_XR_CZ", 0);
}
// The entrances: the men walk out from the back of the set (z 600) down the ramp to z -914, the set 1270 to each side (measured). It stands where
// the ring stands on the table, turned to the player and cut to what fits there; life-size, the player is by the end of the ramp.
static bool on_stage = false; constexpr float STAGE_Z = -150, STAGE_HALF = 790;
static void place_stage(const Head& h, float floor) {
    ring_c[0] = 0; ring_c[1] = 0; ring_c[2] = STAGE_Z;
    if (!life()) { to_table(); const float x = table_p[0] - h.x, z = table_p[2] - h.z, n = std::max(0.05f, std::hypot(x, z)); place_yaw = std::atan2(x, z); place_p[0] += x / n * 220 * place_s; place_p[2] += z / n * 220 * place_s; return; }      // (a little further back than the ring: the ramp comes toward the player)
    place_s = LIFE; place_yaw = std::atan2(-h.fx, -h.fz) + 3.14159265f; const float gx = 95, gz = -1060 - STAGE_Z, c = std::cos(place_yaw) * LIFE, q = std::sin(place_yaw) * LIFE;      // (they look along the set's z)
    place_p[0] = h.x - (gx * c + gz * q); place_p[2] = h.z - (-gx * q + gz * c); place_p[1] = floor;
}
static int dio = 0; static double dio_at = 0, dio_left = 0;      // (the diorama while a move is done to the player: 1 fading to it, 2 there, 3 fading from it, 4 back)
static int ride = 0; static double ride_at = 0; static bool ride_new = false, ride_on = false, ride_whip = false; static float ride_turn = 0, ride_ahead = 0; static float ride_m[16];      // (ExtremeCameraMode: 1 the view is on his head, 2 fading from it)
static float own_head[3]; static bool own_ok = false, own_far = false;      // (his own eyes, as drawn, game units)
static bool small_ring() { return dio == 2 || dio == 3; }
static float half_shown() { return small_ring() ? 430.0f : menu::cut_half(); }
static void place_box() {      // (what's cut out round the ring: the menu's)
    const float half = half_shown(); for (int i = 0; i < 3; i += 2) { box_lo[i] = ring_c[i] - half; box_hi[i] = ring_c[i] + half; }
    box_lo[1] = -20; box_hi[1] = small_ring() ? 640.0f : menu::cut_high();
    if (on_stage) { const float w = life() ? 6000.0f : STAGE_HALF; for (int i = 0; i < 3; i += 2) { box_lo[i] = ring_c[i] - w; box_hi[i] = ring_c[i] + w; } box_lo[1] = -100; box_hi[1] = 2000; }
}
// The play area: its own space stays where it is in the room from one start to the next (the player's starts where they are), and its floor is the floor.
struct Stage { bool ok = false; float x = 0, y = -1.5f, z = 0, yaw = 0; };
static Stage find_stage(XrTime t) {
    Stage s; XrSpaceLocation l{ XR_TYPE_SPACE_LOCATION }; const XrSpaceLocationFlags want = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if (!space_stage || !XR_SUCCEEDED(xrLocateSpace(space_stage, space_local, t, &l)) || (l.locationFlags & want) != want) return s;
    s.ok = true; s.x = l.pose.position.x; s.y = l.pose.position.y; s.z = l.pose.position.z; s.yaw = 2 * std::atan2(l.pose.orientation.y, l.pose.orientation.w); return s;
}
static void keep_place(const Stage& s) {
    if (!s.ok) return;
    const float c = std::cos(s.yaw), q = std::sin(s.yaw), x = table_p[0] - s.x, z = table_p[2] - s.z; auto& m = menu::set;
    m.p[0] = c * x - q * z; m.p[1] = table_p[1] - s.y; m.p[2] = q * x + c * z; m.yaw = table_yaw - s.yaw; m.scale = table_s; m.placed = true;
}
static void kept_place(const Stage& s, const Head& h) {
    const auto& m = menu::set; if (!m.placed || !s.ok || env_place) return;
    const float c = std::cos(s.yaw), q = std::sin(s.yaw), x = s.x + c * m.p[0] + q * m.p[2], y = s.y + m.p[1], z = s.z - q * m.p[0] + c * m.p[2];
    const float far_ = std::hypot(x - h.x, z - h.z); if (far_ > 3.0f || std::fabs(y - h.y) > 2.0f) { LOGX("the ring was left %.1f m away: it starts in front of the player", far_); return; }      // (another room, or a play area drawn anew)
    table_p[0] = x; table_p[1] = y; table_p[2] = z; table_yaw = s.yaw + m.yaw; table_s = m.scale; LOGX("the ring is where it was left: %.2f %.2f %.2f", x, y, z);
}
static bool first(); static void first_place(const Head& h, float floor);
static void place_here(const Head& h, float floor) {     dio = 0; ride = 0; ride_on = false;      // (by the menu's view: on the table, or the player at ringside or in the ring, looking at its middle)
    if (!life()) { to_table(); return; }
    place_yaw = std::atan2(-h.fx, -h.fz); place_s = LIFE; const bool in = menu::set.view != menu::RINGSIDE; const float d = (in ? 120.0f : 430.0f) * LIFE;
    place_p[0] = h.x - std::sin(place_yaw) * d; place_p[2] = h.z - std::cos(place_yaw) * d; place_p[1] = floor - (in ? 90.0f : 0.0f) * LIFE;
    if (first()) first_place(h, floor);
}
// ---- first person -----------------------------------------------------------------------------------------------------
// The player stands in the ring as their wrestler. The view moves with him only while the player walks him (the stick, or a run they
// started); a step in the room walks him after the player; whatever else moves him (a strike's lunge, a throw) leaves the view where
// it is, and once he's on his feet again somewhere else, a short fade takes the player there.
struct Me { bool ok = false, whipped = false; int slot = -1, state = 0; float x = 0, y = 0, z = 0; };
static float ram_f(u32 a) { float q; std::memcpy(&q, ::g_ww_rdram + a, 4); return q; }
static u32 ram_w(u32 a) { u32 q; std::memcpy(&q, ::g_ww_rdram + a, 4); return q; }
static uint16_t ram_h(u32 a) { uint16_t q; std::memcpy(&q, ::g_ww_rdram + (a ^ 2u), 2); return q; }
constexpr u32 MEN = 0x17FEF0, MAN = 0x358;      // (the wrestlers' records; +0x14 state, +0x86 how he runs, +0xA0 who, +0xFC place: its x runs the other way from the drawn arena's)
static Me man_at(int k) { const u32 w = MEN + MAN * u32(k); Me r; r.ok = int16_t(ram_h(w + 0xA0)) > 0; r.slot = k; r.state = int(ram_w(w + 0x14)); r.whipped = (ram_h(w + 0x86) & 0x20) != 0; r.x = -ram_f(w + 0xFC); r.y = ram_f(w + 0x100); r.z = ram_f(w + 0x104); r.ok &= std::isfinite(r.x + r.y + r.z); return r; }
static Me find_me() { if (::g_ww_rdram) for (int k = 0; k < 6; k++) if (ram_w(0x54B7A0u + 4u * u32(k)) == 1) { const Me r = man_at(k); if (r.ok) return r; } return {}; }      // (the slot the first controller drives: NM_SLOT_PAD, mod/src/arcade.h)
static bool first() { return menu::set.view == menu::FIRST; }
static float fp_fade = 0; static bool fp_hide = false, fp_headless = false; static int fp_slot = -1;
static struct { Me last; bool free = false, steering = false, faced = false, there = false, turn = false; float home = 0, spin = 0, level = 0, rest[2]{}, owed[2]{}, left = 0; double blink = -1, at = 0, aside = -1, turned = -1e9; } fp;
static void to_game(float wx, float wz, float& gx, float& gz) { const float c = std::cos(place_yaw) / place_s, q = std::sin(place_yaw) / place_s; gx = wx * c - wz * q; gz = wx * q + wz * c; }
static void to_room(float gx, float gz, float& wx, float& wz) { const float c = std::cos(place_yaw) * place_s, q = std::sin(place_yaw) * place_s; wx = gx * c + gz * q; wz = -gx * q + gz * c; }
static void stand_at(const Me& me, const Head& h, float floor) {      // (the arena put so that he's where the player is)
    float wx, wz; to_room(me.x - ring_c[0], me.z - ring_c[2], wx, wz); place_p[0] = h.x - wx; place_p[2] = h.z - wz; place_p[1] = floor - me.y * LIFE;
    fp.level = me.y; fp.rest[0] = fp.rest[1] = fp.owed[0] = fp.owed[1] = 0; fp.steering = false;
}
static void first_place(const Head& h, float floor) {      // (entering it, and as the match begins: looking at his opponent, or the ring's middle)
    const Me me = find_me(); const double at = fp.at; fp = {}; fp.at = at; fp.home = std::atan2(-h.fx, -h.fz); if (!me.ok) return;
    float gx = -me.x, gz = -me.z; if (const u32 k = ram_w(MEN + MAN * u32(me.slot) + 8); k < 6 && int(k) != me.slot) { const Me o = man_at(int(k)); if (o.ok) { gx = o.x - me.x; gz = o.z - me.z; } }      // (the record's +8: the man he is turned to)
    place_yaw = std::atan2(-h.fx, -h.fz) - (std::hypot(gx, gz) > 1 ? std::atan2(-gx, -gz) : 0.0f); place_s = LIFE; stand_at(me, h, floor); fp.last = me;
}
static void turn_about(const Head& h, float t) { const float c = std::cos(t), q = std::sin(t), x = place_p[0] - h.x, z = place_p[2] - h.z; place_p[0] = h.x + c * x + q * z; place_p[2] = h.z - q * x + c * z; place_yaw += t; }
static void first_turn(Hands& h, const Head& head) {      // (right grip held: the right stick turns the player an eighth at a time)
    static bool was; if (h.grip[1] < 0.6f) { was = false; return; }
    const float x = h.stick[1].x; if (std::fabs(x) > 0.6f && !was) { turn_about(head, std::copysign(0.785398f, x)); fp.home += std::copysign(0.785398f, x); was = true; } else if (std::fabs(x) < 0.3f) was = false; h.stick[1] = {};
}
static float wrap(float a) { return std::atan2(std::sin(a), std::cos(a)); }
// (how far to turn the arena for his opponent to stand where the player mostly looks: 0 if he's too close to say)
static bool look_many = false, play_on = false, play_quiet = true;      // (several men to choose from by looking; the ragdoll playground)
static float off_front(const Me& me, const Head& h) {
    const u32 k = ram_w(MEN + MAN * u32(me.slot) + 8); if (k >= 6 || int(k) == me.slot) return 0; const Me o = man_at(int(k)); if (!o.ok) return 0;
    float x, z; to_room(o.x - ring_c[0], o.z - ring_c[2], x, z); x += place_p[0] - h.x; z += place_p[2] - h.z; if (std::hypot(x, z) < 45 * LIFE) return 0;
    return wrap(fp.home - std::atan2(-x, -z));
}
// (the same for after a fade. With several men it's the player's look that chooses: the arena turns only if his man would be out of sight, and then to where the player looks)
// (the player sees him; the player looks about where he mostly does)
static bool sees_him(float t, const Head& h) { return t != 0 && std::fabs(wrap(fp.home - t - std::atan2(-h.fx, -h.fz))) < 0.6f; }
static bool looks_ahead(const Head& h) { return std::fabs(wrap(fp.home - std::atan2(-h.fx, -h.fz))) < 0.6f; }
static float front_turn(const Me& me, const Head& h, bool must = true) {      // (must: after a move or for the turn itself. Else only if he's out of sight of a player who looks ahead)
    const float t = off_front(me, h); if (!look_many) return must || (std::fabs(t) >= 0.75f && looks_ahead(h) && !sees_him(t, h)) ? t : 0.0f;
    const float gaze = std::atan2(-h.fx, -h.fz), g = wrap(t - fp.home + gaze); if (t == 0 || std::fabs(g) < 0.75f) return 0; fp.home = gaze; return g;
}
// A move done to him: a small ring in front of the player, there to watch, till he's out of it. (States 86, 90, 92, 96: the man's side of one)
static bool diorama_step(const Me& me, const Head& head, float floor, double now) {
    const bool whip = menu::set.moves >= 2 && (me.state == 12 || ((me.state == 3 || me.state == 4) && me.whipped));      // (an Irish whip: 12 in the other's hands, then he runs)
    const bool taken = whip || me.state == 86 || me.state == 90 || me.state == 92 || me.state == 96;
    if (whip && ride != 1) ride_turn = 0; if (whip && !ride_whip) { ride_ahead = std::atan2(-head.fx, -head.fz); LOGX("whipped (state %d)", me.state); } ride_whip = whip || (ride_whip && ride == 1);
    if (!dio && !ride && taken && menu::set.moves >= 2 && fp.faced && fp.blink < 0) { ride = 1; ride_at = now; ride_new = true; LOGX("a move is done to him (state %d): riding along", me.state); }
    if (ride) {      // (on his head till he's on his feet again)
        const bool up = !whip && (me.state == 1 || me.state == 3 || me.state == 4 || me.state == 76 || me.state == 126 || me.state == 150); fp_hide = false; fp_fade = 0;
        if (ride == 1 && up && now - ride_at > 400) { ride = 2; dio_at = now; }
        if (ride == 2) { fp_fade = float(std::min(1.0, (now - dio_at) / 120)); if (now - dio_at >= 120) { ride = 0; ride_on = false; dio = 4; dio_at = now; stand_at(me, head, floor); if (ride_turn != 0) turn_about(head, ride_turn); ride_turn = 0; ride_whip = false; if (menu::set.facing) turn_about(head, front_turn(me, head)); fp.turned = now; fp.aside = -1; fp.spin = 0; LOGX("the ride is over, state %d", me.state); } }
        fp.free = false; fp.last = me; fp.left = 0; fp.owed[0] = fp.owed[1] = 0; fp.steering = false; return true;
    }
    if (!dio) { if (!taken || !menu::set.moves || !fp.faced || fp.blink >= 0) return false; dio = 1; dio_at = now; LOGX("a move is done to him (state %d): the small ring", me.state); }
    if (taken) dio_left = now; const double t = now - dio_at;
    if (dio == 1) { fp_fade = float(std::min(1.0, t / 120)); fp_hide = true; if (t >= 120) { dio = 2; dio_at = now; place_s = 0.0022f; place_p[0] = head.x + head.fx * 1.3f; place_p[1] = head.y - 0.62f; place_p[2] = head.z + head.fz * 1.3f; } }
    else if (dio == 2) { fp_hide = false; fp_fade = float(std::max(0.0, 1 - t / 160)); if (now - dio_left > 650 && t > 900) { dio = 3; dio_at = now; } }
    else if (dio == 3) { fp_hide = false; fp_fade = float(std::min(1.0, t / 120)); if (t >= 120) { dio = 4; dio_at = now; place_s = LIFE; stand_at(me, head, floor); if (menu::set.facing) turn_about(head, front_turn(me, head)); fp.turned = now; fp.aside = -1; fp.spin = 0; LOGX("back in first person, state %d", me.state); } }
    else { fp_hide = true; fp_fade = float(std::max(0.0, 1 - t / 160)); if (t > 160) dio = 0; }
    fp.free = false; fp.last = me; fp.left = 0; fp.owed[0] = fp.owed[1] = 0; fp.steering = false; return true;
}
// Who he goes for: the man the player looks at; of several about as straight ahead, the nearest.
static std::atomic<int> look_man{ -1 }, look_slot{ -1 }; static int flash_man = -1; static double flash_at = -1e9;
// The guest referee (match flag 0x80000; +0xE9 & 4: no side of the match): a pin near him is what he's after, and a slap of the mat counts it
// (lifted.cpp, wrestler_state_166_partner_save_166). He gets down to it as by C-left (try_c_left_action): the game lets him within 200 units
static struct Ref { int cover = -1; float far_ = 99, low[2]{ 9, 9 }, fell[2]{}; bool armed[2]{ true, true }; double want = -1, last = -1e9; } ref; static std::atomic<uint32_t> slap_at{ 0 }; static std::atomic<int> slap_slot{ -1 }, slaps{ 0 }, to_count{ -1 };
static bool is_ref(const Me& me) { return me.ok && (ram_w(0x97EC0u) & 0x80000u) && (::g_ww_rdram[(MEN + MAN * u32(me.slot) + 0xE9) ^ 3u] & 4); }
static bool find_pin(const Me& me) {      // (the man covering another, 68 or 74)
    const int was = ref.cover; ref.cover = -1; if (!is_ref(me)) return false; ref.far_ = 99;
    // (to where their bodies are, +0x120: in a pin the place in the record, +0xFC, can be 2 m off. The nearer of the two men, as within_reach has it)
    auto to = [&](int k) { if (k < 0 || k > 5) return 99.0f; const u32 w = MEN + MAN * u32(k); return float(std::hypot(ram_f(w + 0x120) - me.x, ram_f(w + 0x128) - me.z)) * LIFE; };
    for (int k = 0; k < 6; k++) { const Me o = k == me.slot ? Me{} : man_at(k); if (!o.ok || (o.state != 68 && o.state != 74)) continue; const float d = std::min(to(k), to(int(ram_w(MEN + MAN * u32(k) + 8)))); if (d < ref.far_ || ref.cover < 0) { ref.cover = k; ref.far_ = d; } }
    if (ref.cover != was) { to_count = -1; if (ref.cover >= 0) LOGX("a pin: man %d covers, %.1f m from the referee", ref.cover, ref.far_); else { LOGX("the pin is over (his state %d)", me.state); ref.want = -1; } }
    return ref.cover >= 0 && ref.far_ < 3.5f;
}
static void look_step(const Me& me, const Head& h, double now, int grabbed) {
    if (me.ok && ref.cover >= 0 && ref.far_ < 3.5f) { look_man = ref.cover; look_slot = me.slot; look_many = true; return; }      // (the arena doesn't turn for it)
    if (!me.ok || (!menu::set.aim && grabbed < 0)) { look_man = -1; look_many = false; return; }
    const u32 rec = MEN + MAN * u32(me.slot), mate = ram_w(rec + 0x0C), his = ram_w(rec + 8), area = ram_h(rec + 0x82) & 0x3C5; float ang[6], far_[6], least = 9; int men = 0, here = 0; static double chosen = -1e9;
    for (int k = 0; k < 6; k++) {
        ang[k] = 9; far_[k] = 1e9f; if (k == me.slot || u32(k) == mate) continue; const Me o = man_at(k); if (!o.ok) continue; men++; here += (ram_h(MEN + MAN * u32(k) + 0x82) & area) != 0;
        float x, z; to_room(o.x - ring_c[0], o.z - ring_c[2], x, z); x += place_p[0] - h.x; z += place_p[2] - h.z; far_[k] = std::hypot(x, z);
        ang[k] = std::fabs(std::atan2(x * h.fz - z * h.fx, x * h.fx + z * h.fz)) + std::max(0.0f, far_[k] - 3.0f) * 0.05f - (u32(k) == his ? 0.09f : 0.0f) + (ram_h(MEN + MAN * u32(k) + 0x82) & area ? 0.0f : 0.6f); least = std::min(least, ang[k]);
    }
    look_many = menu::set.aim && men > 1 && (look_many || here > 1 || now - chosen < 20000);      // (a manager at ringside isn't one, till he's been picked. Once so, for the match)
    int best = grabbed; if (grabbed < 0 && least < 0.7f) for (int k = 0; k < 6; k++) if (ang[k] < least + 0.2f && (best < 0 || far_[k] < far_[best])) best = k;
    static const bool say = env_f("NM_XR_PROBE", 0) != 0; static double next; if (say && now > next) { next = now + 500; fprintf(stderr, "[look] his %d best %d of %d:", int(his), best, men); for (int k = 0; k < 6; k++) if (ang[k] < 9) fprintf(stderr, " %d %.2f %.1fm", k, ang[k], far_[k]); fprintf(stderr, " | mate %d, who", int(mate)); for (int k = 0; k < 6; k++) fprintf(stderr, " %d/%03X", int(int16_t(ram_h(MEN + MAN * u32(k) + 0xA0))), unsigned(ram_h(MEN + MAN * u32(k) + 0x82))); fputc('\n', stderr); }
    static int maybe = -1; static double since; if (best != maybe) { maybe = best; since = now; }
    const double wait = grabbed >= 0 ? 0 : std::fabs(fp.spin) > 0.15f || fp.blink >= 0 ? 600 : best >= 0 && !(ram_h(MEN + MAN * u32(best) + 0x82) & area) ? 1000 : 140;      // (a man elsewhere, on the floor while he's in the ring or a manager, only when stared at; longer while the arena is turning after the last one)
    look_slot = me.slot; if (men < 2 && grabbed < 0) { look_man = -1; return; }
    if (best < 0 || now - since < wait) return; look_man = best;
    static int shown = -1; if (u32(best) == his && shown != best) { if (men > 1 && shown >= 0) { flash_man = best; flash_at = chosen = now; LOGX("he goes for man %d, %.1f m away", best, far_[best]); } shown = best; }
}
static void first_step(Hands& h, const Head& head, float floor, double now, bool paused) {
    const Me me = find_me(); const double dt = std::min(100.0, std::max(0.0, now - fp.at)); fp.at = now; fp_headless = false; fp_hide = false; fp_fade = 0; fp_slot = me.slot; if (!me.ok) return;
    if (diorama_step(me, head, floor, now)) return;
    const bool on_feet = me.state == 1 || me.state == 126 || me.state == 150, running = (me.state == 3 || me.state == 4) && !me.whipped, walks_in = me.state == 163, free = on_feet || running || walks_in || me.state == 76;
    const bool push = walks_in || (std::hypot(h.stick[0].x, h.stick[0].y) > 0.4f && !h.lower[0]);
    // the way he went since the last picture, when the player walks him: owed to the view, paid over the time one update takes
    const float dx = me.x - fp.last.x, dz = me.z - fp.last.z, went = std::hypot(dx, dz); const bool same = fp.last.ok && fp.last.slot == me.slot;
    if (same && went > 0 && went < 60 && fp.blink < 0) {
        if (free && fp.free && (running || push)) { fp.owed[0] += dx; fp.owed[1] += dz; fp.left = 34; const float r = std::hypot(fp.rest[0], fp.rest[1]), k = r > 0.5f ? std::min(1.0f, went * 0.25f / r) : 1.0f; for (int i = 0; i < 2; i++) { fp.owed[i] -= fp.rest[i] * k; fp.rest[i] -= fp.rest[i] * k; } }      // (and a quarter of it again, toward standing just where he stands)
    }
    if (fp.left > 0) { const float k = float(std::min(1.0, dt / fp.left)); float wx, wz; to_room(fp.owed[0] * k, fp.owed[1] * k, wx, wz); place_p[0] -= wx; place_p[2] -= wz; fp.owed[0] -= fp.owed[0] * k; fp.owed[1] -= fp.owed[1] * k; fp.left = std::max(0.0f, fp.left - float(dt)); }
    // how far the player's head is from him
    float hx, hz; to_game(head.x - place_p[0], head.z - place_p[2], hx, hz); hx += ring_c[0] + fp.owed[0] - me.x; hz += ring_c[2] + fp.owed[1] - me.z; const float far_ = std::hypot(hx, hz);
    if (fp.blink < 0 && (!same || (free && (!fp.faced || std::fabs(me.y - fp.level) > 20 || (!fp.free && far_ > 34))))) { fp.blink = now; fp.there = fp.turn = false; }
    else if (free && !fp.free) { fp.rest[0] = hx; fp.rest[1] = hz; }
    // (where the player mostly looks: learned while he looks at his opponent, so that looking away from him turns nothing, then or later)
    { const bool sees = sees_him(off_front(me, head), head); if (sees || look_many) fp.home = wrap(fp.home + wrap(std::atan2(-head.fx, -head.fz) - fp.home) * float(1 - std::exp(-dt / (look_many ? 8000 : 2000)))); }
    // the arena turned about the player to bring his opponent back there, once he's gone from the sight of a player who looks ahead: at once in a short fade, or little by little. Never while he's busy with a move or running
    if (menu::set.facing && !look_many && (!play_on || play_quiet) && on_feet && !paused && fp.blink < 0 && (h.grip[1] < 0.6f || menu::set.fists)) {
        const float t = off_front(me, head);
        if (menu::set.facing == 1) { if (std::fabs(t) < 0.75f || !looks_ahead(head) || sees_him(t, head)) fp.aside = -1; else if (fp.aside < 0) fp.aside = now; else if (now - fp.aside > 500 && now - fp.turned > 900) { LOGX("the arena turns %.0f degrees: he's out of sight", t * 57.3f); fp.blink = now; fp.there = false; fp.turn = true; fp.aside = -1; } }
        else if (std::fabs(t) > 0.17f && looks_ahead(head)) fp.spin += (std::copysign(std::min(1.2f, (std::fabs(t) - 0.17f) * 1.6f), t) - fp.spin) * float(1 - std::exp(-dt / 250)); else fp.spin *= float(std::exp(-dt / 150));      // (radians a second)
    } else { fp.aside = -1; fp.spin *= float(std::exp(-dt / 150)); }
    if (menu::set.facing == 2 && std::fabs(fp.spin) > 0.01f) turn_about(head, fp.spin * float(dt / 1000)); else fp.spin = menu::set.facing == 2 ? fp.spin : 0;
    fp.free = free; fp.last = me;
    if (fp.blink >= 0) {      // (out, there, and in again)
        const double t = now - fp.blink; if (t < 120) fp_fade = float(t / 120); else { if (!fp.there) { if (fp.turn) ; else if (fp.faced) stand_at(me, head, floor); else { const double b = fp.blink; first_place(head, floor); fp.blink = b; fp.faced = free; } if (menu::set.facing && free) turn_about(head, front_turn(me, head, fp.turn)); fp.turned = now; fp.turn = false; fp.free = free; fp.there = true; } fp_fade = float(std::max(0.0, 1 - (t - 120) / 160)); if (t > 280) fp.blink = -1; }
        fp.steering = false; fp_hide = true; return;
    }
    if (own_ok) {      // (his body: out of sight only while the player's head is where his is: further apart than the menu says and it's there to see. He leans ahead as he runs)
        const float hy = (head.y - place_p[1]) / place_s + ring_c[1], x = hx + me.x - own_head[0], z = hz + me.z - own_head[2], y = own_head[1] < me.y + 105 ? hy - own_head[1] : 0.0f, d = std::sqrt(x * x + y * y + z * z), least = menu::own_distance() / LIFE + (play_on ? 16 : 0), most = free && (running || push) ? std::max(62.0f, least + 14) : least;
        own_far = d > (own_far ? most - 7 : most); static const bool say = env_f("NM_XR_PROBE", 0) != 0; static double next; if (say && now > next) { next = now + 200; fprintf(stderr, "[own] %.0f units from his head, state %d, %s\n", d, me.state, own_far ? "seen" : "hidden"); }
    } else own_far = !free && far_ >= 34;
    fp_hide = !own_far;
    if (fp_hide && (me.state == 80 || me.state == 81 || me.state == 85)) { fp_hide = false; fp_headless = true; }      // (his own grapple is always to be seen: from inside him all but his head)
    // a step in the room walks him there, unless the player does something else with him
    bool busy = paused || push || !on_feet || h.lower[0] || h.lower[1] || h.upper[0] || h.upper[1] || h.grip[0] > 0.3f || h.trigger[0] > 0.3f || h.trigger[1] > 0.3f || std::hypot(h.stick[1].x, h.stick[1].y) > 0.3f;
    const float ex = hx - fp.rest[0], ez = hz - fp.rest[1], e = std::hypot(ex, ez); fp.steering = !busy && e > (fp.steering ? 8.0f : 22.0f);
    if (fp.steering) { float wx, wz; to_room(ex / e, ez / e, wx, wz); wx /= place_s; wz /= place_s; h.stick[0].x = wx * -head.fz + wz * head.fx; h.stick[0].y = wx * head.fx + wz * head.fz; }
}
static u32 part[160]; static uint8_t part_bone[160]; static int parts_n = 0;      // (what the player's own wrestler is drawn from: model_slot_bones, +0x14 what a bone draws, whose +8 is the next: what joins it to its neighbours)
static void find_parts() {
    parts_n = 0; if (fp_slot < 0) return;
    for (u32 b = 0; b < 48; b++) { u32 d = ram_w((b < 28 ? 0x4EBDC0u + 0x1810u * u32(fp_slot) + 0xDCu * b : 0x4B9EE0u + 0x1130u * u32(fp_slot) + 0xDCu * (b - 28)) + 0x14u); for (int g = 0; g < 6 && d >= 0x80000400u && d < 0x80800000u && parts_n < 160; g++) { part_bone[parts_n] = uint8_t(b); part[parts_n++] = d & 0x1FFFFFFFu; d = ram_w((d & 0x1FFFFFFFu) + 8); } }
}
static int my_bone(uint64_t key) {      // (which bone of his a drawn thing belongs to, -1: none of his)
    if ((key >> 32 & 255) != 1) return -1;
    for (int i = 0; i < parts_n; i++) if (part[i] == (u32(key) & 0x1FFFFFFFu)) return part_bone[i];
    return -1;
}
// ---- the player's own hands --------------------------------------------------------------------------------------------
// His wrestler's hands and forearms, as the game draws them (its bones 9 10 11 the left, 17 18 16 the right), put where the controllers
// are. The points are in the model's own standing pose: arms straight down, thumbs to the front (z), the fingers at y -8, the wrist at 9
// and the elbow at 20 (measured). The upper arm (12, 19) is drawn together into the elbow, which closes the end of the forearm.
enum Part7 : uint8_t { NOT_A_HAND, LEFT_HAND, RIGHT_HAND, LEFT_ELBOW, RIGHT_ELBOW };
static std::vector<uint8_t> hand_part; static struct { bool ok = false; float c[3]{}, elbow = 20; } hand_shape[2];
static void find_hands(const Frame& f) {      // (once for each game update)
    hand_part.assign(f.xf.size(), NOT_A_HAND); float near_[2][16], far_[2][16]; bool has_near[2]{}, has_far[2]{};
    auto at = [](const Xf& x, float* o) { put_together(x.b, x.b, 1, o); };
    std::vector<int8_t> bone(f.xf.size(), -1);
    for (size_t i = 0; i < f.xf.size(); i++) {
        const Xf& x = f.xf[i]; if (x.target != 0 || x.kind != 1 || !x.key) continue; const int b = my_bone(x.key); bone[i] = int8_t(b);
        if (b == 9 || b == 10 || b == 17 || b == 18) { const int h = b > 10; hand_part[i] = uint8_t(LEFT_HAND + h); if (!has_near[h]) { at(x, near_[h]); has_near[h] = true; } }
        if (b == 12 || b == 19) { const int h = b == 19; hand_part[i] = uint8_t(LEFT_ELBOW + h); if (!has_far[h]) { at(x, far_[h]); has_far[h] = true; } }
    }
    for (size_t i = 0; i < f.xf.size(); i++) if (bone[i] == 11 || bone[i] == 16) {      // (the forearm, and what joins it to the hand and to the upper arm: each moves with one of them)
        const int h = bone[i] == 16; float m[16]; at(f.xf[i], m); float dn = 0, df = 0; for (int q = 0; q < 12; q++) { if (has_near[h]) dn += std::fabs(m[q] - near_[h][q]); if (has_far[h]) df += std::fabs(m[q] - far_[h][q]); }
        hand_part[i] = uint8_t((has_far[h] && df < 0.02f && df < dn ? LEFT_ELBOW : LEFT_HAND) + h);
    }
    float lo[2][3], hi[2][3], top[2] = { -1e9f, -1e9f }; for (int h = 0; h < 2; h++) for (int q = 0; q < 3; q++) { lo[h][q] = 1e9f; hi[h][q] = -1e9f; }
    for (const V& v : f.v) {
        if (v.xf >= hand_part.size()) continue; const int t = hand_part[v.xf]; if (t != LEFT_HAND && t != RIGHT_HAND) continue; const int h = t - LEFT_HAND, b = bone[v.xf]; const float q[3] = { v.x, v.y, v.z };
        if (b == 11 || b == 16) top[h] = std::max(top[h], v.y); else for (int i = 0; i < 3; i++) { lo[h][i] = std::min(lo[h][i], q[i]); hi[h][i] = std::max(hi[h][i], q[i]); }
    }
    for (int h = 0; h < 2; h++) { auto& S = hand_shape[h]; S.ok = hi[h][0] > lo[h][0] && hi[h][0] - lo[h][0] < 60 && hi[h][1] - lo[h][1] < 60; if (!S.ok) continue; for (int i = 0; i < 3; i++) S.c[i] = (lo[h][i] + hi[h][i]) / 2; S.elbow = top[h] > S.c[1] ? top[h] : S.c[1] + 20; }
}
static void turned(const XrQuaternionf& q, const float* v, float* o) {
    const float tx = 2 * (q.y * v[2] - q.z * v[1]), ty = 2 * (q.z * v[0] - q.x * v[2]), tz = 2 * (q.x * v[1] - q.y * v[0]);
    o[0] = v[0] + q.w * tx + q.y * tz - q.z * ty; o[1] = v[1] + q.w * ty + q.z * tx - q.x * tz; o[2] = v[2] + q.w * tz + q.x * ty - q.y * tx;
}
// (OpenXR's grip: x through the palm, -z from the little finger to the thumb, y back toward the elbow; a held fist leans 20 degrees)
static void hand_in_room(int h, const XrPosef& p, float* o) {      // (a point of the model's, row vector, to metres in the room)
    const float c = 0.94f * LIFE, q = 0.342f * LIFE; const float ax[3][3] = { { -LIFE, 0, 0 }, { 0, c, q }, { 0, q, -c } }; std::memset(o, 0, 64); o[15] = 1;
    for (int r = 0; r < 3; r++) turned(p.orientation, ax[r], o + r * 4);
    const float t[3] = { p.position.x, p.position.y, p.position.z }; for (int i = 0; i < 3; i++) o[12 + i] = t[i] - (hand_shape[h].c[0] * o[i] + hand_shape[h].c[1] * o[4 + i] + hand_shape[h].c[2] * o[8 + i]);
}
static void drawn_together(const float* m, const float* at, float* o) { std::memset(o, 0, 64); o[15] = 1; for (int i = 0; i < 3; i++) o[12 + i] = at[0] * m[i] + at[1] * m[4 + i] + at[2] * m[8 + i] + m[12 + i]; }

// ---- fists ------------------------------------------------------------------------------------------------------------
// A soft punch is the fist itself: when it touches a man's head, chest or belly, as he is drawn, the game gives him its light strike's hit
// there and then (lifted.cpp, run_wrestler_state_step). A hard one sets off the wrestler's own strong strike: STRIKE (B) held down (the game
// takes B let go within a quarter of a second as light, still held then as strong: measured 0.25 s and 0.30 s). At a man on the mat a soft one taps B.
static std::atomic<int> touch_slot{ -1 }, touch_man{ -1 }, touch_hand{ 1 }, strong_hand{ -1 }; static std::atomic<uint32_t> strong_at{ 0 }; static std::atomic<uint32_t> touch_at{ 0 }, touch_done{ 0 };
static bool one_of(int s, std::initializer_list<int> l) { for (int q : l) if (q == s) return true; return false; }
static bool can_hit(const Me& m) { return m.ok && (one_of(m.state, { 1, 48, 78, 126, 150 }) || ((m.state == 3 || m.state == 4) && !m.whipped)); }
static bool is_down(int state) { return one_of(state, { 49, 57, 79 }); }
static bool can_be_hit(int k) {      // (the states the game's own light strike works on, and not while it lets nothing touch him: +0x80 & 0xC0, +0xF6 & 5)
    const Me m = man_at(k); if (!m.ok || !one_of(m.state, { 1, 3, 4, 23, 24, 27, 34, 35, 45, 46, 47, 48, 50, 51, 52, 53, 76, 77, 78, 80, 126, 150 })) return false;
    const u32 w = MEN + MAN * u32(k), f = ram_h(w + 0x80); return (!(f & 0xC0) || (f & 0x200)) && !(::g_ww_rdram[(w + 0xF6) ^ 3u] & 5);
}
static struct Fist { float p[8][3]{}; double t[8]{}; int n = 0; bool armed = true;  float peak = 0, red = 0, was[3]{}; bool has = false, shut = false, squeezed = false, used = false; float go = 0, out = 0; int near_ = -1, wait_man = -1, wait_part = 0; double wait_till = 0; XrPosef shown{}; } fist[2];
static struct { double since = -1, until = 0, over = -1e9, landed = -1e9; int hand = 0; float peak = 0; bool run = false; } press;
// what can be touched: each man's head, chest and belly, as boxes in the model's own pose (measured), with the fist's size and a little more round them
struct Body { int man, xf, part; }; static std::vector<Body> bodies;
static const float BOX[3][6] = { { -11, 62, -12, 11, 90, 11 }, { -18, 34, -12, 18, 62, 19 }, { -13, -6, -13, 13, 36, 13 } };
static void find_bodies(const Frame& f, int me) {      // (once for each game update)
    bodies.clear(); static const u32 BONE[3] = { 5, 3, 2 }; u32 want[6][3]{};
    for (int k = 0; k < 6; k++) if (k != me && man_at(k).ok) for (int b = 0; b < 3; b++) want[k][b] = ram_w(0x4EBDC0u + 0x1810u * u32(k) + 0xDCu * BONE[b] + 0x14u) & 0x1FFFFFFFu;
    for (size_t i = 0; i < f.xf.size(); i++) { const Xf& x = f.xf[i]; if (x.target != 0 || x.kind != 1 || (x.key >> 32 & 255) != 1) continue; const u32 q = u32(x.key) & 0x1FFFFFFFu; for (int k = 0; k < 6; k++) for (int b = 0; b < 3; b++) if (want[k][b] && want[k][b] == q) bodies.push_back({ k, int(i), b }); }
}
static void fist_buzz(int h, float much, int ms) {
    const float k = menu::vibration_strength() * much; if (k <= 0) return; XrHapticActionInfo hi{ XR_TYPE_HAPTIC_ACTION_INFO }; hi.action = act[A_BUZZ]; hi.subactionPath = hand_path[h];
    XrHapticVibration v{ XR_TYPE_HAPTIC_VIBRATION, nullptr, XrDuration(ms) * 1000000, XR_FREQUENCY_UNSPECIFIED, std::min(1.0f, k) }; xrApplyHapticFeedback(ses, &hi, reinterpret_cast<XrHapticBaseHeader*>(&v));
}
// Both forearms up in front of the face: his guard (the game's R, held). Down again, or the stick pushed, ends it.
static float his_distance(const Me& me, int& him) { const u32 o = ram_w(MEN + MAN * u32(std::max(me.slot, 0)) + 8); him = o < 6 ? int(o) : -1; if (him < 0) return 99; const Me m = man_at(him); return m.ok ? std::hypot(m.x - me.x, m.z - me.z) * LIFE : 99; }
static bool guard_up; static float guard_blue;
// ---- hulking up: both fists closed and shaken fast fill him with power; full, for ten seconds (not counted while he holds a man, or can't act) the grips take hold of men themselves, a hard punch drops one limp, and blows
// don't stagger him. One throw uses it up. (menu::set.play: 0 never, 1 by hulking up, 2 always, 3 always, and the others only stand there)
static struct Hulk { float charge = 0, left = 0, glow = 0; bool shaking = false; std::atomic<bool> on{ false }; double t = 0, full_at = -1e9, buzz = 0; struct { float p[3]{}, v[3]{}, dir[3]{}, from[3]{}, peak = 0; double turned = -1e9; int turns = 0; bool has = false; } h[2]; } hulk;
static bool play_power() { return play_on && (menu::set.play >= 2 || hulk.on); }
static bool play_holds(); static bool play_able = true;
static void fist_buzz(int h, float much, int ms);
static void hulk_end(const char* why) { if (hulk.on) { LOGX("the power's gone: %s", why); fist_buzz(0, 0.4f, 120); fist_buzz(1, 0.4f, 120); } hulk.on = false; hulk.left = hulk.charge = 0; }
static void hulk_step(const Hands& h, const Head& head, const Me& me, bool armed, bool frozen, double now) {
    Hulk& u = hulk; const float dt = std::clamp(float(now - u.t) / 1000, 0.0f, 0.1f); u.t = now; u.shaking = false; const bool may = play_on && menu::set.play == 1;
    if (!may) { if (u.on || u.charge > 0) hulk_end("it's over"); u.glow += ((play_power() ? 0.55f : 0.0f) - u.glow) * std::min(1.0f, dt * 6); arcade_xr_hum(0, false); return; }
    if (frozen) { for (auto& q : u.h) { q.has = false; q.turns = 0; } arcade_xr_hum(0, false); return; }
    static const float force_ = env_f("NM_XR_HULK", 0); bool both = true; float hard = 0;
    for (int i = 0; i < 2; i++) {      // (a stroke: from where the fist turns back to where it turns back again. Short ones, one after another)
        auto& q = u.h[i]; const float at[3] = { h.pose[i].position.x - head.x, h.pose[i].position.y - head.y, h.pose[i].position.z - head.z }; if (!h.seen[i] || h.grip[i] < 0.5f || armed) { q.has = false; q.turns = 0; both = false; continue; }
        if (!q.has) { q.has = true; q.turns = 0; q.peak = 0; q.turned = now; for (int c = 0; c < 3; c++) { q.p[c] = q.from[c] = at[c]; q.v[c] = q.dir[c] = 0; } both = false; continue; }
        if (dt > 0.001f) { const float k = 1 - std::exp(-dt / 0.018f); for (int c = 0; c < 3; c++) { q.v[c] += ((at[c] - q.p[c]) / dt - q.v[c]) * k; q.p[c] = at[c]; } }
        const float go = std::sqrt(q.v[0] * q.v[0] + q.v[1] * q.v[1] + q.v[2] * q.v[2]), along = q.v[0] * q.dir[0] + q.v[1] * q.dir[1] + q.v[2] * q.dir[2];
        if (go > 0.45f && along < 0.2f * go) { const float far_ = std::hypot(std::hypot(at[0] - q.from[0], at[1] - q.from[1]), at[2] - q.from[2]); q.turns = now - q.turned < 420 && far_ < 0.36f && q.peak > 0.55f ? q.turns + 1 : 0; q.turned = now; q.peak = 0; for (int c = 0; c < 3; c++) { q.from[c] = at[c]; q.dir[c] = q.v[c] / go; } }
        q.peak = std::max(q.peak, go); if (now - q.turned > 420) q.turns = 0; both &= q.turns >= 3; hard += std::min(go, 4.0f) * 0.5f;
    }
    static float vigour = 0; vigour += (hard - vigour) * std::min(1.0f, dt * 5); u.shaking = both; static bool was_; if (both && !was_) LOGX("he shakes his fists, %.0f%%", u.charge * 100); if (!both && was_) LOGX("his fists stop, %.0f%%", u.charge * 100); was_ = both;
    static int before = 0; static double hit_at = -1e9; const bool in_ = one_of(me.state, { 45, 46, 49, 51, 53 }), hit = me.state != before && in_ && now - hit_at > 700; before = me.state; if (in_) hit_at = now;      // (one blow goes through several of them)
    if (!u.on) {
        if (hit && u.charge > 0.02f) { LOGX("a hit costs him some of it (state %d)", me.state); u.charge = std::max(0.0f, u.charge - 0.3f); }
        u.charge = std::clamp(u.charge + (both ? dt / 2.6f * std::clamp(vigour / 1.1f, 0.7f, 1.5f) : -dt / 1.6f), 0.0f, 1.0f); if (force_ > 0 && me.state == 1) { static double at_ = -1e9; if (now - at_ > 1000 * force_) { at_ = now; u.charge = 1; } }      // (NM_XR_HULK, a test: power by itself every so many seconds)
        if (both && now - u.buzz > 70) { u.buzz = now; for (int i = 0; i < 2; i++) fist_buzz(i, 0.12f + 0.75f * u.charge * u.charge, 60); }
        if (u.charge >= 1) { u.on = true; u.left = 10; u.full_at = now; LOGX("hulked up"); for (int i = 0; i < 2; i++) fist_buzz(i, 1.0f, 450); }
    } else {
        u.charge = 1; if (!play_holds() && play_able) { const float was = u.left; u.left -= dt; if (u.left <= 0) hulk_end("time's up"); else if (u.left < 3 && int(was * 2) != int(u.left * 2)) for (int i = 0; i < 2; i++) fist_buzz(i, 0.35f, 40); }
    }
    const float want = u.on ? (u.left < 3 && !play_holds() ? 0.55f + 0.45f * std::sin(float(now) * 0.02f) : 1.0f) : u.charge * 0.65f; u.glow += (want - u.glow) * std::min(1.0f, dt * 14); arcade_xr_hum(u.on ? 0.0f : u.charge * (both ? 1.0f : 0.5f), u.on);
}
static void guard_step(Hands& h, const Head& head, double now) {
    static double since = -1; bool up = h.seen[0] && h.seen[1] && std::hypot(h.stick[0].x, h.stick[0].y) < 0.4f; const float lax = guard_up ? 1.0f : 0.0f;
    for (int i = 0; i < 2 && up; i++) {
        const float kn[3] = { 0, -1, 0 }; float d[3]; turned(h.pose[i].orientation, kn, d); const XrVector3f& p = h.pose[i].position; const float x = p.x - head.x, y = p.y - head.y, z = p.z - head.z;      // (d: from the elbow to the knuckles)
        up = d[1] > 0.6f - 0.15f * lax && y > -0.26f - 0.08f * lax && y < 0.14f && x * head.fx + z * head.fz > 0.04f && std::hypot(x, z) < 0.46f + 0.06f * lax;
    }
    if (!up) since = -1; else if (since < 0) since = now;
    const bool was = guard_up; guard_up = up && (was || now - since > 70) && press.since < 0; if (guard_up != was) LOGX("his guard %s", guard_up ? "up" : "down");
    if (guard_up) {      // (block and reverse at once, as the arcade mode's DEFEND does. Some reversals count only just after a press: pressed afresh all the while.
                         //  By a man on the mat neither: they'd be his pin and pick-up)
        const Me me = find_me(); int him = -1; const float far_ = his_distance(me, him); static const bool block_only = getenv("NM_XR_BLOCK_ONLY") != nullptr;
        const bool mat = him >= 0 && is_down(man_at(him).state) && far_ < 1.6f, beat = std::fmod(now - since, 200.0) < 130, stand = me.state == 1 || me.state == 76;
        bool lunge = false; for (int k = 0; k < 6 && me.ok; k++) { const Me o = k == me.slot ? Me{} : man_at(k); lunge |= o.ok && o.state == 80 && std::hypot(o.x - me.x, o.z - me.z) * LIFE < 2.2f; }      // (a man going for a hold: the
        static bool told; if (lunge != told && lunge && !block_only) LOGX("a grab coming: he reverses (state %d)", me.state); told = lunge;                                                      // L stance alone shoves him off; the guard would let him)
        if (lunge && !mat && !block_only && (stand || me.state == 107)) { h.trigger[1] = 0; h.trigger[0] = 1; }
        else { h.trigger[1] = !mat && (stand || beat || block_only) ? 1.0f : 0.0f; h.trigger[0] = !mat && beat && !block_only ? 1.0f : 0.0f; }
    }
    guard_blue += ((guard_up ? 1.0f : 0.0f) - guard_blue) * 0.35f;
}
// What the player's hands press for him, after all else has been read: a grab (A, tapped or held), a throw (A or B with a direction), a taunt (the N64 stick)
static struct { double until = -1; bool a = false, b = false, taunt = false, dir = false; XrVector2f s{}; } force;
static void force_now(Hands& h, double now) { if (now >= force.until) return; h.lower[1] |= force.a; h.upper[1] |= force.b; if (force.taunt) h.lower[0] = true; if (force.taunt || force.dir) h.stick[0] = force.s; }
static struct { double at = -1, over = -1e9, began = -1e9; int man = -1; bool hand[2]{}, firm[2]{}; double shut_at[2]{ -1e9, -1e9 }; } grab; static std::atomic<int> grab_kind{ 0 }; static std::atomic<uint32_t> grab_till{ 0 };
// (gold hands: his grapple is on, from the grab itself, through the hold, to the end of the move)
static float gold;
static void gold_step(const Me& me, double now) {
    static bool was; const bool on = me.ok && (me.state == 80 || me.state == 81 || me.state == 85 || (grab.at >= 0 || now - grab.over < 350));
    static int before = 0; if (me.state == 81 && before != 81 && now - grab.began < 4000) { LOGX("he has hold of him, %.0f ms after the hand closed (the hold: %08X)", now - grab.began, ram_w(MEN + MAN * u32(me.slot) + 0x78)); fist_buzz(0, 1.0f, 160); fist_buzz(1, 1.0f, 160); } before = me.state;
    if (on != was) LOGX("gold hands %s (state %d)", on ? "on" : "off", me.state); was = on; gold += ((on ? 1.0f : 0.0f) - gold) * 0.35f;
}
static void ref_step(const Hands& h, const Me& me, double now) {      // (a slap: the hand comes down fast and gets to the mat, or stops short of it below the knee. Again once it has been lifted)
    if (!find_pin(me)) { ref.armed[0] = ref.armed[1] = true; ref.low[0] = ref.low[1] = 9; return; }
    const float mat = place_p[1] + (me.y - ring_c[1]) * place_s;
    for (int i = 0; i < 2; i++) {
        const Fist& q = fist[i]; if (!h.seen[i] || q.n < 4) continue; const float y = h.pose[i].position.y - mat; ref.low[i] = std::min(ref.low[i], y);
        if (!ref.armed[i]) { if (y > ref.low[i] + 0.07f) { ref.armed[i] = true; ref.fell[i] = 0; ref.low[i] = 9; } continue; }
        int k = q.n - 2; while (k > 0 && k > q.n - 7 && now - q.t[k % 8] < 28) k--; const float dt = float(q.t[(q.n - 1) % 8] - q.t[k % 8]) / 1000; if (dt < 0.008f || dt > 0.14f) continue;
        const float v = (q.p[(q.n - 1) % 8][1] - q.p[k % 8][1]) / dt; ref.fell[i] = std::max(ref.fell[i], -v); if (ref.fell[i] < 1.1f || ref.fell[i] > 14) { if (v > 0.3f) { ref.fell[i] = 0; ref.low[i] = y; } continue; }      // (low: the lowest of this fall, not of the one before)
        const bool hit = y < 0.14f || (ref.low[i] < 0.55f && -v < 0.35f * ref.fell[i]); if (!hit || now - ref.last < 90) { if (v > 0.3f) { ref.fell[i] = 0; ref.low[i] = y; } continue; }      // (stopped, or on its way up again)
       
        ref.armed[i] = false; ref.low[i] = y; ref.last = now; const bool near_ = ref.far_ < 2.0f, down = me.state == 166; LOGX("a slap of the mat, %s, %.1f m/s, %.2f m over it, the pin %.1f m away (state %d)", i ? "right" : "left", ref.fell[i], y, ref.far_, me.state); ref.fell[i] = 0;
        if (!near_ && !down) continue; slaps = SDL_GetTicks() - slap_at < 900 ? std::min(2, slaps + 1) : 1; slap_at = SDL_GetTicks(); slap_slot = me.slot; fist_buzz(i, 1.0f, 80); if (!down) ref.want = now;
    }
    if (me.state == 166 || now - ref.want > 700) ref.want = -1; to_count = ref.want >= 0 ? me.slot : -1;      // (till he's down at it)
}
static void taunt_step(const Hands& h, const Head& head, const Me& me, double now) {      // (both hands held high, or both arms straight out to the sides)
    static double since = -1; static bool done; int way = 0;
    if (h.seen[0] && h.seen[1]) {
        float y[2], side[2]; for (int i = 0; i < 2; i++) { y[i] = h.pose[i].position.y - head.y; side[i] = (h.pose[i].position.x - head.x) * -head.fz + (h.pose[i].position.z - head.z) * head.fx; }
        if (y[0] > 0.1f && y[1] > 0.1f) way = 1; else if (side[0] < -0.55f && side[1] > 0.55f && std::fabs(y[0] + 0.2f) < 0.28f && std::fabs(y[1] + 0.2f) < 0.28f) way = 2;
    }
    // (hands in the air, still or waving: a dip of a moment doesn't end it, and he goes on with it for as long as they're up)
    static double last = -1, taunted = -1e9; static int held = 0; if (way) { last = now; held = way; } else if (held == 1 && now - last < 350) way = 1;
    if (!way) { since = -1; done = false; held = 0; return; } if (since < 0) since = now; if (done && way == 1 && me.state == 1 && now - taunted > 2500) done = false;
    if (!done && now - since > 300 && me.state == 1) { done = true; taunted = now; force = {}; force.until = now + 250; force.taunt = true; force.s = { 0, way == 1 ? 1.0f : -1.0f }; LOGX("a taunt, arms %s", way == 1 ? "high" : "wide"); }
}
// ---- weapons -----------------------------------------------------------------------------------------------------------
// What the game calls match objects (0x16AE10, 0xB4 each: +0 its kind, +8 who holds it, +0x20 flags: 4 it lies there, +0x44 place) and draws from
// bones of their own (0x84630). He holds one in his right hand (bone 17); here it's in the player's, whichever took it up: where it is
// from his hand, as drawn, is where it is from theirs. It hits by touch, as the fists do, and the game gives the hit of its own swing.
constexpr u32 THINGS = 0x16AE10, THING = 0xB4;
static struct Arm {
    bool on = false, shut = false; int hand = 1, thing = -1, kind = -1, xf = -1; bool rel_ok = false; float rel[16]{}; std::vector<std::array<float, 3>> pts; float tip[3]{}, reach = 0;
    float p[8][3]{}; double t[8]{}; int n = 0; bool ready = true; float go = 0, peak = 0; double landed = -1e9; float was[16]{}; bool has = false; bool grip[2]{}; int near_[2]{ -1, -1 };
} arm;
static std::atomic<int> arm_want{ 0 }, arm_slot{ -1 }, arm_man{ -1 }, arm_hard{ 0 }; static std::atomic<uint32_t> arm_want_at{ 0 }, arm_hit_at{ 0 }, arm_pull_at{ 0 }, arm_pulling_at{ 0 }; static float arm_v[3]; static std::atomic<int> lay_slot{ -1 };
static bool armed(const Me& me) { return me.ok && (::g_ww_rdram[(MEN + MAN * u32(me.slot) + 0xEF) ^ 3u] & 1); }
static int thing_near(const XrVector3f& p, const float* ip) {      // (one lying there that the hand can take: beside it on the floor, the hand no higher than a hanging arm's)
    const float g[3] = { p.x * ip[0] + p.y * ip[4] + p.z * ip[8] + ip[12], p.x * ip[1] + p.y * ip[5] + p.z * ip[9] + ip[13], p.x * ip[2] + p.y * ip[6] + p.z * ip[10] + ip[14] }; int best = -1; float far_ = 0.85f / LIFE;
    for (int o = 0; o < 6; o++) {
        const u32 q = THINGS + THING * u32(o); const int kind = int(ram_w(q + 4)), fl = ram_h(q + 0x20); if (int(ram_w(q)) == -1 || kind < 0 || kind > 0x1E || kind == 0x19 || int(ram_w(q + 8)) != -1 || !(fl & 4) || (fl & 0x4000)) continue;
        const float d = std::hypot(g[0] + ram_f(q + 0x44), g[2] - ram_f(q + 0x4C)), up = (g[1] - ram_f(q + 0x48)) * LIFE; if (d < far_ && up > -0.5f && up < 1.0f) { far_ = d; best = o; }
    }
    return best;
}
static bool inverse4(const float* m, float* o); static void place_matrix(float* o);
static void arm_step(Hands& h, const Head& head, double now) {
    const Me me = find_me(); const bool on = armed(me); Arm& a = arm; if (!me.ok) return; arm_slot = me.slot;
    float pm[16], ip[16]; place_matrix(pm); const bool ok = inverse4(pm, ip);
    bool now_shut[2], opened[2]; for (int i = 0; i < 2; i++) { const bool shut = h.grip[i] > (a.grip[i] ? 0.3f : 0.55f); now_shut[i] = shut && !a.grip[i]; opened[i] = !shut && a.grip[i]; a.grip[i] = shut; }
    if (on != a.on) {
        a.on = on; a.n = 0; a.has = a.rel_ok = false; a.ready = false; a.peak = 0; a.xf = -1; if (on) { a.thing = int(ram_w(MEN + MAN * u32(me.slot) + 0x3C)); a.kind = a.thing >= 0 && a.thing < 7 ? int(ram_w(THINGS + THING * u32(a.thing))) : -1; if (!a.grip[a.hand] && a.grip[a.hand ^ 1]) a.hand ^= 1; a.shut = a.grip[a.hand]; fist_buzz(a.hand, 0.9f, 90); }
        LOGX("%s (thing %d, kind %d, the %s hand, state %d)", on ? "he has a weapon" : "the weapon's gone", a.thing, a.kind, a.hand ? "right" : "left", me.state);
    }
    if (!on) {
        for (int i = 0; i < 2 && ok; i++) {
            const int o = h.seen[i] && can_hit(me) ? thing_near(h.pose[i].position, ip) : -1; if (o >= 0 && a.near_[i] < 0) fist_buzz(i, 0.3f, 25); a.near_[i] = o;      // (a tick as the hand comes to one)
            if (!now_shut[i] || fist[i].near_ >= 0) continue;
            if (o < 0) if (env_f("NM_XR_PROBE", 0) != 0) for (int k = 0; k < 3; k++) { const u32 q = THINGS + THING * u32(k); const XrVector3f& p = h.pose[i].position; const float gx = p.x * ip[0] + p.y * ip[4] + p.z * ip[8] + ip[12], gy = p.x * ip[1] + p.y * ip[5] + p.z * ip[9] + ip[13], gz = p.x * ip[2] + p.y * ip[6] + p.z * ip[10] + ip[14]; LOGX("a hand closed: thing %d at %.0f %.0f %.0f flags %X holder %d; the hand %.0f %.0f %.0f, he %.0f %.0f %.0f", k, -ram_f(q + 0x44), ram_f(q + 0x48), ram_f(q + 0x4C), ram_h(q + 0x20), int(ram_w(q + 8)), gx, gy, gz, me.x, me.y, me.z); }
            if (o >= 0) { a.hand = i; arm_want = 100 + o; arm_want_at = SDL_GetTicks(); fist[i].used = true; LOGX("a hand closed on thing %d, kind %d", o, int(ram_w(THINGS + THING * u32(o)))); }
            else if (me.y >= 45) LOGX("a hand closed on nothing, state %d", me.state); else if (me.state == 1) { a.hand = i; arm_pull_at = SDL_GetTicks(); fist[i].used = true; }
        }
        return;
    }
    const int i = a.hand; if (a.grip[i]) a.shut = true; if (!h.seen[i]) { a.n = 0; return; }
    // (how fast its far end goes, in the room)
    float m[16]; hand_in_room(i, h.pose[i], m); float tip[3] = { a.tip[0] - hand_shape[1].c[0] + hand_shape[i].c[0], a.tip[1] - hand_shape[1].c[1] + hand_shape[i].c[1], a.tip[2] - hand_shape[1].c[2] + hand_shape[i].c[2] }, at[3]; for (int c = 0; c < 3; c++) at[c] = tip[0] * m[c] + tip[1] * m[4 + c] + tip[2] * m[8 + c] + m[12 + c];
    const float hd[3] = { head.x, head.y, head.z }; for (int c = 0; c < 3; c++) at[c] -= hd[c]; std::memcpy(a.p[a.n % 8], at, 12); a.t[a.n % 8] = now; a.n++;
    int k = a.n - 2; while (k >= 0 && k > a.n - 8 && now - a.t[k % 8] < 45) k--; float v[3]{};
    if (k >= 0) { const float dt = float(now - a.t[k % 8]) / 1000; if (dt > 0.02f && dt < 0.14f) { const float* o = a.p[k % 8]; for (int c = 0; c < 3; c++) v[c] = (at[c] - o[c]) / dt; a.go = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (a.go > 40) { a.n = 0; a.go = 0; } } else if (dt >= 0.14f) { a.n = 0; a.go = 0; } }
    if (a.go < 1.2f) { a.peak = 0; if (now - a.landed > 350) a.ready = true; } else a.peak = std::max(a.peak, a.go);
    if (opened[i] && a.shut) {      // (let go: dropped, or thrown the way the hand goes)
        const Fist& f = fist[i]; float w[3]{}; int j = f.n - 2; while (j >= 0 && j > f.n - 8 && now - f.t[j % 8] < 60) j--; if (j >= 0 && f.n > 0) { const float dt = float(f.t[(f.n - 1) % 8] - f.t[j % 8]) / 1000; if (dt > 0.02f && dt < 0.2f) for (int c = 0; c < 3; c++) w[c] = (f.p[(f.n - 1) % 8][c] - f.p[j % 8][c]) / dt; }
        const float fast = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]); a.shut = false;
        if (fast > 2.2f && fast < 20) { float gx, gz; to_game(w[0], w[2], gx, gz); const float per = 1.5f / 30; arm_v[0] = -gx * per; arm_v[2] = gz * per; arm_v[1] = std::clamp(w[1] / LIFE * per, -6.0f, 14.0f) + 4; arm_want = 3; } else arm_want = 2;
        arm_want_at = SDL_GetTicks(); LOGX("he lets go of it, the hand at %.1f m/s", fast);
    }
    // (a man on the mat: the game's own blow at him, B tapped, for a swing down)
    int him = -1; const float far_ = his_distance(me, him);
    if (him >= 0 && is_down(man_at(him).state) && far_ < 2.0f && a.ready && a.go > 3 && v[1] < -0.5f * a.go && can_hit(me) && press.since < 0) { a.ready = false; a.landed = now; press.since = now; press.until = now + 110; press.hand = i; LOGX("the weapon at the man on the mat, %.1f m/s", a.go); fist_buzz(i, 0.6f, 60); }
    h.grip[i] = 0;
}
static void find_arm(const Frame& f) {      // (once for each game update: which drawn thing it is, its points, and where it is from his hand)
    Arm& a = arm; a.xf = -1; if (!a.on || a.thing < 0 || a.thing > 6) return; u32 its[12]; int n = 0;
    for (u32 d = ram_w(0x84630u + 0xDCu * u32(a.thing) + 0x14u); n < 12 && d >= 0x80000400u && d < 0x80800000u; d = ram_w((d & 0x1FFFFFFFu) + 8)) its[n++] = d & 0x1FFFFFFFu;
    const u32 h17 = ram_w(0x4EBDC0u + 0x1810u * u32(std::max(fp_slot, 0)) + 0xDCu * 17 + 0x14u) & 0x1FFFFFFFu; int hand = -1;
    for (size_t i = 0; i < f.xf.size(); i++) { const Xf& x = f.xf[i]; if (x.target != 0 || x.kind != 1 || (x.key >> 32 & 255) != 1) continue; const u32 q = u32(x.key) & 0x1FFFFFFFu; if (q == h17 && hand < 0) hand = int(i); for (int j = 0; j < n && a.xf < 0; j++) if (its[j] == q) a.xf = int(i); }
    static bool told; const bool ok = a.xf >= 0 && hand >= 0; if (ok != told) LOGX("the weapon's picture: %d, his hand's %d, of %d things it's drawn from", a.xf, hand, n); told = ok; if (!ok) { a.xf = -1; return; }
    float A[16], H[16], iH[16]; put_together(f.xf[size_t(a.xf)].b, f.xf[size_t(a.xf)].b, 1, A); put_together(f.xf[size_t(hand)].b, f.xf[size_t(hand)].b, 1, H); if (!inverse4(H, iH)) return; mul4(A, iH, a.rel);
    {   // (a stick's handle runs beside his fist, not through it: brought to its middle. A chair or a table stays as he holds it)
        float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f }; for (const V& v : f.v) if (v.xf == u32(a.xf)) { const float q[3] = { v.x, v.y, v.z }; for (int c = 0; c < 3; c++) { lo[c] = std::min(lo[c], q[c]); hi[c] = std::max(hi[c], q[c]); } }
        int big = 0; for (int c = 1; c < 3; c++) if (hi[c] - lo[c] > hi[big] - lo[big]) big = c; float wide = 0; for (int c = 0; c < 3; c++) if (c != big) wide = std::max(wide, hi[c] - lo[c]);
        if (hi[0] > lo[0] && wide < (hi[big] - lo[big]) * 0.45f) { float mid[3], o[3], d[3], dot_ = 0, len = 0; for (int c = 0; c < 3; c++) mid[c] = (lo[c] + hi[c]) / 2;
            for (int c = 0; c < 3; c++) { o[c] = mid[0] * a.rel[c] + mid[1] * a.rel[4 + c] + mid[2] * a.rel[8 + c] + a.rel[12 + c]; d[c] = a.rel[big * 4 + c]; dot_ += (hand_shape[1].c[c] - o[c]) * d[c]; len += d[c] * d[c]; }
            float off[3], much = 0; for (int c = 0; c < 3; c++) { off[c] = hand_shape[1].c[c] - (o[c] + d[c] * dot_ / std::max(len, 1e-6f)); much += off[c] * off[c]; } if (much < 18 * 18) for (int c = 0; c < 3; c++) a.rel[12 + c] += off[c]; }
    }
    a.pts.clear(); a.reach = 0; std::vector<std::array<float, 3>> all; for (const V& v : f.v) if (v.xf == u32(a.xf)) all.push_back({ v.x, v.y, v.z });
    const size_t step = all.size() / 24 + 1; for (size_t i = 0; i < all.size(); i++) { float q[3]; for (int c = 0; c < 3; c++) q[c] = all[i][0] * a.rel[c] + all[i][1] * a.rel[4 + c] + all[i][2] * a.rel[8 + c] + a.rel[12 + c]; const float d = std::hypot(std::hypot(q[0] - hand_shape[1].c[0], q[1] - hand_shape[1].c[1]), q[2] - hand_shape[1].c[2]); if (d > a.reach) { a.reach = d; std::memcpy(a.tip, q, 12); } if (i % step == 0) a.pts.push_back(all[i]); }
    if (!a.rel_ok) LOGX("a weapon %.2f m long from the hand, %zu points, kind %d", a.reach * LIFE, all.size(), a.kind); a.rel_ok = !all.empty();
}
static void arm_matrix(const float* hand, float* o) {      // (hand: where the hand that holds it is, game units. The left holds it as the right does)
    float r[16]; std::memcpy(r, arm.rel, 64); for (int c = 0; c < 3; c++) r[12 + c] += hand_shape[arm.hand].c[c] - hand_shape[1].c[c]; float h[16]; std::memcpy(h, hand, 64); h[3] = h[7] = h[11] = 0; h[15] = 1; mul4(r, h, o);
}
static void arm_touch(const std::vector<float>& wm, double now) {
    Arm& a = arm; if (!a.on || a.xf < 0 || !a.rel_ok || size_t(a.xf) * 16 + 16 > wm.size()) { a.has = false; return; } const float* M = &wm[size_t(a.xf) * 16]; float from[16]; std::memcpy(from, a.has ? a.was : M, 64); std::memcpy(a.was, M, 64); a.has = true;
    const Me me = find_me(); if (!a.ready || a.peak < 2.2f || now - a.landed < 350) return; int man = -1, part_ = 0;
    for (const Body& b : bodies) {
        if (size_t(b.xf) * 16 + 16 > wm.size()) continue; float iv[16]; if (!inverse4(&wm[size_t(b.xf) * 16], iv)) continue; const float* B = BOX[b.part]; const float pad = 5;
        for (size_t i = 0; i < a.pts.size() && man < 0; i++) for (int st = 0; st <= 4 && man < 0; st++) {
            const float t = float(st) / 4; float p[3]; bool in = true; for (int c = 0; c < 3; c++) { const float q0 = a.pts[i][0] * from[c] + a.pts[i][1] * from[4 + c] + a.pts[i][2] * from[8 + c] + from[12 + c], q1 = a.pts[i][0] * M[c] + a.pts[i][1] * M[4 + c] + a.pts[i][2] * M[8 + c] + M[12 + c]; p[c] = q0 + (q1 - q0) * t; }
            for (int c = 0; c < 3 && in; c++) { const float v = p[0] * iv[c] + p[1] * iv[4 + c] + p[2] * iv[8 + c] + iv[12 + c]; in = v > B[c] - pad && v < B[3 + c] + pad; }
            if (in) { man = b.man; part_ = b.part; }
        }
        if (man >= 0) break;
    }
    if (man < 0) return; a.ready = false; a.landed = now; const bool hard = a.peak > menu::hard_punch() * 1.7f;
    if (!can_hit(me) || !can_be_hit(man)) { LOGX("a swing that can't count: his state %d, man %d's %d", me.state, man, man_at(man).state); return; }
    arm_man = man; arm_hard = hard; arm_hit_at = SDL_GetTicks(); LOGX("a %s swing of the weapon, %.1f m/s, on man %d's %s", hard ? "hard" : "light", a.peak, man, part_ == 0 ? "head" : part_ == 1 ? "chest" : "belly"); fist_buzz(a.hand, 1.0f, hard ? 160 : 90);
}
static void fists_step(Hands& h, const Head& head, double now, bool held_up) {      // (now: the moment the hands were asked for, even from picture to picture)
    for (int i = 0; i < 2; i++) {      // (the arms reach a little further than the player's, the more they're stretched: the game's men keep about a metre apart)
        fist[i].shown = h.pose[i]; const float x = h.pose[i].position.x - head.x, z = h.pose[i].position.z - head.z, d = std::hypot(x, z), more = std::min(0.32f, std::max(0.0f, d - 0.35f) * 1.0f);
        if (d > 0.1f) { fist[i].shown.position.x += x / d * more; fist[i].shown.position.z += z / d * more; }
    }
    if (held_up) { const bool holds = play_holds(); for (Fist& q : fist) { q.n = 0; q.red = holds ? 0.0f : 1.0f; q.has = false; q.used = true; q.wait_man = q.near_ = -1; } press.since = -1; guard_up = false; guard_blue = 0; if (!holds) gold = 0; return; }
    const bool power = play_power(), shakes = hulk.shaking;
    { const Me m = find_me(); ref_step(h, m, now); if (ref.cover >= 0 && ref.far_ < 3.5f) { for (Fist& q : fist) { q.wait_man = -1; q.near_ = -1; } } }
    arm_step(h, head, now); if (arm.on || shakes) { guard_up = false; guard_blue += (0 - guard_blue) * 0.35f; } else guard_step(h, head, now);      // (R or L would make him drop it)
    {   // (a hand closed on him: a grab. One hand: a light grapple. Both within a moment: a strong one)
        const Me m = find_me(); bool took = false;
        for (int i = 0; i < 2; i++) { Fist& q = fist[i]; if (arm.on && i == arm.hand) { q.shut = q.squeezed = q.used = true; q.wait_man = -1; continue; } const bool shut = h.grip[i] > (q.shut ? 0.35f : 0.55f), now_shut = shut && !q.shut; q.shut = shut; took |= shut && q.near_ >= 0; q.squeezed = h.grip[i] > 0.2f; if (!shut) q.used = false; else if (power || shakes) q.used = true; if (q.squeezed) q.wait_man = -1;      // (with the power the grip takes hold of the man himself: play_draw)
            // (closed beside him, or already closed as it gets there; once for each time it closes. A fist on its way fast may still be a hard punch: not till it slows)
            if (now_shut) grab.shut_at[i] = now;
            if (grab.at < 0 && h.grip[i] > 0.55f && !q.used && h.seen[i] && (now_shut || q.go < 3) && q.near_ >= 0 && can_hit(m) && can_be_hit(q.near_) && now - grab.over > 500 && press.since < 0) { grab.at = grab.began = now; grab_kind = 0; force = {}; force.until = now + 240; force.a = true; grab.man = q.near_; grab.hand[0] = grab.hand[1] = grab.firm[0] = grab.firm[1] = false; grab.hand[i] = q.used = true; fist_buzz(i, 0.7f, 50); } }
        // (strong: both grips pressed right in, by him or just closed. A hand only resting on its grip isn't holding him)
        if (grab.at >= 0) for (int i = 0; i < 2; i++) if (Fist& q = fist[i]; !grab.firm[i] && h.seen[i] && h.grip[i] > 0.8f && !(arm.on && i == arm.hand) && (grab.hand[i] || (!q.used && (q.near_ >= 0 || now - grab.shut_at[i] < 300)))) { grab.firm[i] = true; if (!grab.hand[i]) { grab.hand[i] = q.used = true; fist_buzz(i, 0.7f, 50); } }
        if (grab.at >= 0 && (now - grab.at > 215 || (grab.firm[0] && grab.firm[1]))) { const bool both = grab.firm[0] && grab.firm[1]; grab_kind = both ? 2 : 1; grab_till = SDL_GetTicks() + 700; LOGX("a grab with %s, at man %d (state %d), the grips %.2f and %.2f", both ? "both hands" : "one hand", grab.man, man_at(grab.man).state, h.grip[0], h.grip[1]); for (Fist& q : fist) if (q.shut) q.used = true; grab.at = -1; grab.over = now; grab.hand[0] = grab.hand[1] = false; }
        if (took || power || shakes || m.state == 80 || m.state == 81) h.grip[0] = h.grip[1] = 0;
    }
    if (h.grip[0] > 0.3f && h.grip[1] > 0.3f) h.grip[0] = h.grip[1] = 0;      // (two fists, not a hold on the arena)
    const Me me = find_me(); gold_step(me, now); int him = -1; const float far_ = his_distance(me, him); const bool ready = can_hit(me) && press.since < 0 && now - press.over > 60, counts = ref.cover >= 0 && ref.far_ < 2.0f, down = !counts && him >= 0 && is_down(man_at(him).state);
    const bool use = counts || me.state == 166 || me.state == 80 || me.state == 81 || (can_hit(me) || me.state == 76) && (him < 0 || far_ > 2.5f || down || can_be_hit(him));      // (red: nothing a punch does now would count)
    const bool runs = (me.state == 3 || me.state == 4) && !me.whipped;
    for (int i = 0; i < 2; i++) {
        Fist& q = fist[i]; q.red += (((power ? play_able : use) ? 0.0f : 1.0f) - q.red) * 0.35f; if (!h.seen[i]) { q.n = 0; q.has = false; continue; }
        const float at[3] = { h.pose[i].position.x - head.x, h.pose[i].position.y - head.y, h.pose[i].position.z - head.z }; std::memcpy(q.p[q.n % 8], at, 12); q.t[q.n % 8] = now; q.n++;
        int k = q.n - 2; while (k >= 0 && k > q.n - 8 && now - q.t[k % 8] < 50) k--; if (k < 0) continue;
        const float dt = float(now - q.t[k % 8]) / 1000; if (dt < 0.02f || dt > 0.14f) { if (dt > 0.14f) { q.n = 0; q.has = false; } continue; } const float* o = q.p[k % 8];
        const float vx = (at[0] - o[0]) / dt, vy = (at[1] - o[1]) / dt, vz = (at[2] - o[2]) / dt, all = std::sqrt(vx * vx + vy * vy + vz * vz), ahead = vx * head.fx + vz * head.fz; if (all > 14) { q.n = 0; q.has = false; continue; }      // (a jump of the tracking's)
        const float go = ahead > 0.35f * all ? std::sqrt(ahead * ahead + (vy > 0 ? vy * vy * 0.5f : 0)) : 0;      // (forward; a hook or an uppercut has some of it)
        static double held_since = -1; if (me.state != 81) held_since = -1; else if (held_since < 0) held_since = now;
        if (held_since >= 0 && now - held_since > 180 && all > 1.6f && now >= force.until + 600) {      // (he has hold of him: the way the hands go is the move)
            const float side = vx * -head.fz + vz * head.fx; force = {}; force.until = now + 130; (i ? force.a : force.b) = true; const char* way = ahead > 0 ? "forward" : "back";
            if (std::fabs(vy) > 0.6f * all) { force.dir = true; force.s = { 0, vy > 0 ? 1.0f : -1.0f }; way = vy > 0 ? "up" : "down"; } else if (std::fabs(side) > 0.6f * all) { force.dir = true; force.s = { side > 0 ? 1.0f : -1.0f, 0 }; way = side > 0 ? "right" : "left"; }
            LOGX("a throw, %s hand, %s, %.1f m/s (the hold: %08X)", i ? "right" : "left", way, all, ram_w(MEN + MAN * u32(me.slot) + 0x78)); fist_buzz(i, 0.8f, 80);
        }
        if (all < 0.8f || ahead < -0.3f) { q.armed = true; q.peak = 0; }
        q.peak = std::max(q.peak, go); q.go = go; q.out = ahead; if (shakes) { q.armed = false; continue; }
        if (arm.on || counts || !q.armed || !ready || press.since >= 0 || grab.at >= 0 || now - grab.over < 900) continue;      // (nor a punch while a grab is taking hold)
        if (runs && !shakes) {      // (while he runs, any punch at all is his running attack: B)
            if (go > 1.8f && at[0] * head.fx + at[2] * head.fz > 0.15f) { q.armed = false; q.used = true; q.wait_man = -1; press.since = now; press.until = now + 500; press.run = true; press.hand = i; LOGX("a punch on the run, %s, %.1f m/s, his man %.2f m away", i ? "right" : "left", go, far_); fist_buzz(i, 0.6f, 60); } continue; }
        if (power && go > menu::hard_punch() && !down) continue;      // (with the power it's the fist itself that drops him: play_draw)
        if (go > menu::hard_punch()) { q.armed = false; q.used = true; q.wait_man = -1; press.since = now; press.until = now + 360; press.hand = i; press.peak = go; strong_hand = i; strong_at = SDL_GetTicks(); LOGX("a hard punch, %s, %.1f m/s, his man %.2f m away", i ? "right" : "left", go, far_); fist_buzz(i, 0.6f, 60); continue; }
        if (down && !q.squeezed && far_ < 1.7f && go > 1.8f && at[0] * head.fx + at[2] * head.fz > 0.2f) { q.armed = false; press.since = now; press.until = now + 110; press.hand = i; LOGX("a punch at the man on the mat, %.1f m/s", go); fist_buzz(i, 0.4f, 40); }
    }
    if (press.since < 0) press.run = false; else if (press.run) { if (me.state != 3 && me.state != 4) press.until = now; else if (me.state == 4 && now - press.since < 900) press.until = now + 300; }      // (held till the attack is on, or the run is over. Thrown back by the ropes, B counts once he's running again)
    if (press.since >= 0) { if (now < press.until) h.upper[1] = true; else { press.since = -1; press.over = now; } }
}
static void fists_touch(const std::vector<float>& wm, double now) {      // (where the men are drawn in this picture, against the way each fist has gone since the last)
    float pm[16], ip[16]; place_matrix(pm); if (!inverse4(pm, ip)) return; const Me me = find_me();
    for (int i = 0; i < 2; i++) {
        Fist& q = fist[i]; const float kn[3] = { 0, -0.05f, 0 }; float o[3]; turned(q.shown.orientation, kn, o); const XrVector3f& s = q.shown.position; const float w[3] = { s.x + o[0], s.y + o[1], s.z + o[2] };      // (the knuckles)
        float g[3]; for (int c = 0; c < 3; c++) g[c] = w[0] * ip[c] + w[1] * ip[4 + c] + w[2] * ip[8 + c] + ip[12 + c];
        float from[3]; std::memcpy(from, q.has ? q.was : g, 12); if (std::hypot(std::hypot(from[0] - g[0], from[1] - g[1]), from[2] - g[2]) > 60) std::memcpy(from, g, 12); std::memcpy(q.was, g, 12); q.has = q.n > 0;
        q.near_ = -1; for (const Body& b : bodies) {      // (close enough to take hold of: his head or chest)
            float iv[16]; if (b.part == 2 || size_t(b.xf) * 16 + 16 > wm.size() || !inverse4(&wm[size_t(b.xf) * 16], iv)) continue; const float* B = BOX[b.part]; bool in = true;
            for (int c = 0; c < 3 && in; c++) { const float v = g[0] * iv[c] + g[1] * iv[4 + c] + g[2] * iv[8 + c] + iv[12 + c]; in = v > B[c] - 26 && v < B[3 + c] + 26; }
            if (in) { q.near_ = b.man; break; }
        }
        int man = -1, part_ = 0; if (q.n > 0) for (const Body& b : bodies) {
            if (size_t(b.xf) * 16 + 16 > wm.size() || man >= 0) continue; float iv[16]; if (!inverse4(&wm[size_t(b.xf) * 16], iv)) continue; const float* B = BOX[b.part]; const float pad = 10;
            for (int st = 0; st <= 4 && man < 0; st++) {
                const float t = float(st) / 4, p[3] = { from[0] + (g[0] - from[0]) * t, from[1] + (g[1] - from[1]) * t, from[2] + (g[2] - from[2]) * t }; bool in = true;
                for (int c = 0; c < 3 && in; c++) { const float v = p[0] * iv[c] + p[1] * iv[4 + c] + p[2] * iv[8 + c] + iv[12 + c]; in = v > B[c] - pad && v < B[3 + c] + pad; }
                if (in) { man = b.man; part_ = b.part; }
            }
        }
        // (a slow touch may be a hand on its way to take hold of him: it's a punch only when it comes back. A quick one is at once)
        if (q.wait_man >= 0) { if (grab.at >= 0 || press.since >= 0 || q.squeezed) { q.wait_man = -1; continue; } if (now > q.wait_till) { q.wait_man = -1; continue; } if (q.out > -0.25f) continue; man = q.wait_man; part_ = q.wait_part; q.wait_man = -1; }
        else {
            if (man < 0 || !q.armed || q.squeezed || q.peak < menu::soft_punch() || (q.peak > menu::hard_punch() && play_power()) || press.since >= 0 || now - press.landed < 220) continue;
            if (q.peak < 2.6f) { q.armed = false; q.wait_man = man; q.wait_part = part_; q.wait_till = now + 500; continue; }
        }      // (a punch counts once, from when it's thrown to when the fist slows or comes back; thrown from right up against him, too)
        if ((me.state == 3 || me.state == 4) && !me.whipped) { q.armed = false; press.since = now; press.until = now + 500; press.run = true; press.hand = i; LOGX("a touch on the run, %s", i ? "right" : "left"); fist_buzz(i, 0.6f, 60); continue; }
        q.armed = false; if (!can_hit(me) || !can_be_hit(man)) { LOGX("a touch that can't count: his state %d, man %d's %d", me.state, man, man_at(man).state); continue; }
        press.landed = now; touch_man = man; touch_hand = i; touch_at = SDL_GetTicks(); touch_slot = me.slot; LOGX("a soft punch, %s, %.1f m/s, on man %d's %s", i ? "right" : "left", q.peak, man, part_ == 0 ? "head" : part_ == 1 ? "chest" : "belly"); fist_buzz(i, 1.0f, 70);
    }
}
static void probe_first(double now, const Head& h) {
    static const bool on = env_f("NM_XR_PROBE", 0) != 0; static double next; if (!on || now < next || !fp.last.ok) return; next = now + 100; float x, z; to_game(h.x - place_p[0], h.z - place_p[2], x, z);
    if (const u32 o = ram_w(MEN + MAN * u32(std::max(fp.last.slot, 0)) + 8); o < 6) { const Me he = man_at(int(o)); static int was = -1; if (he.state != was) { was = he.state; fprintf(stderr, "[foe] %.0f state %d, %.2f m away\n", now, he.state, std::hypot(he.x - fp.last.x, he.z - fp.last.z) * LIFE); } }
    fprintf(stderr, "[fp] %.0f slot %d state %d him %.0f %.0f %.0f you %.0f %.0f rest %.0f %.0f steer %d fade %.2f hide %d front %.0f yaw %.0f whip %d\n", now, fp.last.slot, fp.last.state, fp.last.x, fp.last.y, fp.last.z, x, z, fp.rest[0], fp.rest[1], int(fp.steering), fp_fade, int(fp_hide), off_front(fp.last, h) * 57.2958f, place_yaw * 57.2958f, int(find_me().whipped)); fflush(stderr);
}
static void table_here(const Head& h) { table_yaw = std::atan2(-h.fx, -h.fz); table_p[0] = h.x + h.fx * 0.8f; table_p[1] = h.y - 0.45f; table_p[2] = h.z + h.fz * 0.8f; table_s = 0.00075f; }
static void place_matrix(float* o) {     // (row vectors: game point x this = metres)
    const float c = std::cos(place_yaw) * place_s, s = std::sin(place_yaw) * place_s; const float m[16] = { c, 0, -s, 0, 0, place_s, 0, 0, s, 0, c, 0, 0, 0, 0, 1 }; std::memcpy(o, m, 64);
    for (int i = 0; i < 3; i++) o[12 + i] = place_p[i] - (ring_c[0] * m[i] + ring_c[1] * m[4 + i] + ring_c[2] * m[8 + i]);
    if (ride_on) { float t[16]; mul4(o, ride_m, t); std::memcpy(o, t, 64); }
}
static bool place_by_hand(const Hands& h, const Head& head) {
    static int mode; static float p0[3], s0, yaw0, d0, a0; static XrVector3f h0;
    const int m = h.grip[1] > 0.6f && h.seen[1] ? (h.grip[0] > 0.6f && h.seen[0] ? 2 : 1) : 0;
    const XrVector3f R = h.pose[1].position, L = h.pose[0].position;
    const float dx = R.x - L.x, dy = R.y - L.y, dz = R.z - L.z, d = std::max(0.05f, std::sqrt(dx * dx + dy * dy + dz * dz)), a = std::atan2(-dz, dx);
    if (m != mode) { mode = m; std::memcpy(p0, place_p, 12); s0 = place_s; yaw0 = place_yaw; h0 = R; d0 = d; a0 = a; }
    if (life()) {      // (life-size: the floor stays the floor, the arena is pulled along three times as far as the hand goes, and turns about the player)
        if (first()) { if (m == 2) { turn_about(head, std::atan2(std::sin(a - a0), std::cos(a - a0))); a0 = a; } return m == 2; }
        if (m == 1) { place_p[0] = p0[0] + 3 * (R.x - h0.x); place_p[2] = p0[2] + 3 * (R.z - h0.z); }
        if (m == 2) { const float t = a - a0, c = std::cos(t), q = std::sin(t), x = p0[0] - head.x, z = p0[2] - head.z; place_p[0] = head.x + c * x + q * z; place_p[2] = head.z - q * x + c * z; place_yaw = yaw0 + t; }
        return m != 0;
    }
    if (m == 1) { place_p[0] = p0[0] + R.x - h0.x; place_p[1] = p0[1] + R.y - h0.y; place_p[2] = p0[2] + R.z - h0.z; }
    if (m == 2) { place_s = std::min(0.02f, std::max(0.0002f, s0 * d / d0)); place_yaw = yaw0 + (a - a0); }
    if (m) { std::memcpy(table_p, place_p, 12); table_yaw = place_yaw; table_s = place_s; }
    return m != 0;
}

// ExtremeCameraMode: the arena moved and turned so that his eyes stay where the player's were as it began. Their own moves come on top.
static void ride_step(const Frame& f, float k, const Head& head, double now, int update) {
    static int at = -1, seen = -1, n = 0; if (update != seen || n != int(f.xf.size())) { seen = update; n = int(f.xf.size()); at = -1; for (int i = 0; i < n && at < 0; i++) { const Xf& x = f.xf[size_t(i)]; if (x.target == 0 && x.kind == 1 && x.key && my_bone(x.key) == 5) at = i; } }
    own_ok = at >= 0; if (!own_ok) return; float W[16]; put_together(f.xf[size_t(at)].a, f.xf[size_t(at)].b, k, W); for (int c = 0; c < 3; c++) own_head[c] = 79 * W[4 + c] + 10 * W[8 + c] + W[12 + c];
    static double last; const float dt = float(std::min(60.0, std::max(1.0, now - last))); last = now; if (!ride) { ride_on = false; return; }
    float pm[16], H[16]; ride_on = false; place_matrix(pm); mul4(W, pm, H); static float R0[3][3], S[3][3], c_[3], h0[3]; float R[3][3], e[3];
    for (int r = 0; r < 3; r++) { const float l = std::sqrt(H[r * 4] * H[r * 4] + H[r * 4 + 1] * H[r * 4 + 1] + H[r * 4 + 2] * H[r * 4 + 2]); for (int c = 0; c < 3; c++) R[r][c] = H[r * 4 + c] / std::max(l, 1e-9f); }
    const float low = ram_f(MEN + MAN * u32(std::max(fp_slot, 0)) + 0x100) + 13, g[3] = { own_head[0], std::max(own_head[1], low), own_head[2] };      // (not under the floor he's on)
    for (int c = 0; c < 3; c++) e[c] = g[0] * pm[c] + g[1] * pm[4 + c] + g[2] * pm[8 + c] + pm[12 + c];
    if (ride_new) { ride_new = false; std::memcpy(R0, R, sizeof R); h0[0] = c_[0] = head.x; h0[1] = c_[1] = head.y; h0[2] = c_[2] = head.z; for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) S[r][c] = r == c; }
    const float soft = now - ride_at < 350 ? 110.0f : 40.0f, t = 1 - std::exp(-dt / soft);
    // (whipped, the way he runs is ahead of the player, round again as the ropes throw him back, and out of the corner he's sent into. Then it stays so till he's up)
    if (const Me me = find_me(); ride_whip && ride == 1 && me.ok && menu::set.moves == 2 && one_of(me.state, { 3, 4, 12, 23, 24, 52 })) {
        const float a = float(int(ram_w(MEN + MAN * u32(me.slot) + 0x10C)) & 4095) * 6.2831853f / 4096; float x, z; to_room(-std::sin(a), std::cos(a), x, z);
        ride_turn += wrap(ride_ahead - std::atan2(-x, -z) - ride_turn) * (1 - std::exp(-dt / 130));
    }
    const float turn_c = std::cos(ride_turn), turn_s = std::sin(ride_turn), whip_m[3][3] = { { turn_c, 0, -turn_s }, { 0, 1, 0 }, { turn_s, 0, turn_c } };
    for (int c = 0; c < 3; c++) c_[c] += (e[c] - c_[c]) * t;
    for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) { const float m = menu::set.moves < 3 ? whip_m[r][c] : R[0][r] * R0[0][c] + R[1][r] * R0[1][c] + R[2][r] * R0[2][c]; S[r][c] += (m - S[r][c]) * t; }
    auto unit = [](float* v) { const float l = std::max(1e-6f, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])); for (int i = 0; i < 3; i++) v[i] /= l; };
    unit(S[0]); const float d = S[0][0] * S[1][0] + S[0][1] * S[1][1] + S[0][2] * S[1][2]; for (int i = 0; i < 3; i++) S[1][i] -= d * S[0][i]; unit(S[1]);
    S[2][0] = S[0][1] * S[1][2] - S[0][2] * S[1][1]; S[2][1] = S[0][2] * S[1][0] - S[0][0] * S[1][2]; S[2][2] = S[0][0] * S[1][1] - S[0][1] * S[1][0];
    std::memset(ride_m, 0, 64); ride_m[15] = 1; for (int c = 0; c < 3; c++) { for (int r = 0; r < 3; r++) ride_m[r * 4 + c] = S[r][c]; ride_m[12 + c] = h0[c] - (c_[0] * S[0][c] + c_[1] * S[1][c] + c_[2] * S[2][c]); }
    ride_on = true; static double next; static const bool say = env_f("NM_XR_PROBE", 0) != 0; if (say && now > next) { next = now + 150; fprintf(stderr, "[ride] eyes %.0f %.0f %.0f, his up %.2f %.2f %.2f, turned %.0f\n", g[0], g[1], g[2], S[1][0], S[1][1], S[1][2], ride_turn * 57.3f); }
}

// ---- the menu, the vibration, the sound's place -------------------------------------------------------------------------
static std::atomic<bool> menu_up{ false }, motor{ false }, live_entrances{ true };
static XrSwapchain menu_sc = XR_NULL_HANDLE; static std::vector<VkImage> menu_img; static std::vector<uint32_t> menu_px; static bool menu_new, menu_shown; static XrPosef menu_pose;
static bool start_menu() {
    XrSwapchainCreateInfo ci{ XR_TYPE_SWAPCHAIN_CREATE_INFO }; ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    uint32_t n = 0; xrEnumerateSwapchainFormats(ses, 0, &n, nullptr); std::vector<int64_t> fm(n); xrEnumerateSwapchainFormats(ses, n, &n, fm.data()); ci.format = PIC; for (int64_t f : fm) if (f == VK_FORMAT_R8G8B8A8_SRGB) ci.format = f;
    ci.sampleCount = 1; ci.width = menu::W; ci.height = menu::H; ci.faceCount = ci.arraySize = ci.mipCount = 1; if (!xr_ok(xrCreateSwapchain(ses, &ci, &menu_sc), "the menu's picture")) { menu_sc = XR_NULL_HANDLE; return false; }
    xrEnumerateSwapchainImages(menu_sc, 0, &n, nullptr); std::vector<XrSwapchainImageVulkan2KHR> im(n, { XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR }); if (!xr_ok(xrEnumerateSwapchainImages(menu_sc, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(im.data())), "the menu's pictures")) return false;
    for (auto& i : im) menu_img.push_back(i.image);
    return true;
}
// A click of the left stick opens it (while the stick is pushed to walk, only a longer press: he may press it in by accident); pressed again, or B, closes it. While it's up, and until every button is let go after it, the game sees none of them.
static int run_menu(Hands& h, const Head& head, double now) {
    static double since = 0; static bool was_click, wait_free, was[8]; int did = 0; const bool click = h.click[0];
    if (click && !was_click) since = now;
    const bool still = std::hypot(h.stick[0].x, h.stick[0].y) < 0.5f, opening = !menu_up && !wait_free && click && ((!was_click && still) || (since > 0 && now - since > 350)), closing = menu_up && click && !was_click; was_click = click;
    const bool is[8] = { h.stick[0].y > 0.6f, h.stick[0].y < -0.6f, h.stick[0].x < -0.6f, h.stick[0].x > 0.6f, h.trigger[0] > 0.6f, h.trigger[1] > 0.6f, h.lower[1], h.upper[1] }; bool hit[8]; for (int i = 0; i < 8; i++) { hit[i] = is[i] && !was[i]; was[i] = is[i]; }
    if (opening && menu_sc) {
        since = 0; menu_up = true; menu::open(); did = menu::MOVED; const float turn = std::atan2(-head.fx, -head.fz);
        menu_pose.orientation = { 0, std::sin(turn / 2), 0, std::cos(turn / 2) }; menu_pose.position = { head.x + head.fx * 0.95f, head.y - 0.06f, head.z + head.fz * 0.95f };
    } else if (menu_up) did = closing ? int(menu::CLOSED) : menu::step({ hit[0], hit[1], hit[2], hit[3], hit[4], hit[5], hit[6], hit[7] });
    if (did & menu::CLOSED) { menu_up = false; wait_free = true; }
    if (did & (menu::MOVED | menu::CHANGED)) { menu::draw(menu_px); menu_new = true; }
    if (wait_free && !menu_up) { bool any = h.menu || h.click[0] || h.lower[0] || h.upper[0] || h.grip[0] > 0.3f; for (bool b : is) any |= b; wait_free = any; }
    if (menu_up || wait_free) { Hands none; for (int i = 0; i < 2; i++) { none.pose[i] = h.pose[i]; none.seen[i] = h.seen[i]; none.grip[i] = wait_free && !menu_up ? 0 : h.grip[i]; } h = none; }
    return did;
}
static bool copy_menu() {      // (its new picture into the runtime's; true: to be released once sent)
    if (!menu_new || !menu_sc) return false;
    uint32_t i = 0; XrSwapchainImageAcquireInfo a{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO }; if (!xr_ok(xrAcquireSwapchainImage(menu_sc, &a, &i), "the menu's acquire")) return false;
    XrSwapchainImageWaitInfo w{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION }; xr_ok(xrWaitSwapchainImage(menu_sc, &w), "the menu's wait");
    VkDeviceSize off = 0; std::memcpy(upload(menu_px.size() * 4, off), menu_px.data(), menu_px.size() * 4);
    barrier(menu_img[i], 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    const VkBufferImageCopy c{ off, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { uint32_t(menu::W), uint32_t(menu::H), 1 } }; vkCmdCopyBufferToImage(fr->cb, fr->up.b, menu_img[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    barrier(menu_img[i], 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    menu_new = false; return true;
}
static void buzz(double now, bool felt) {      // (the game's motor, on and off as it asks; `felt`: a taste of the menu's new strength)
    static bool on; static double taste = 0; static int said = 0; if (felt) taste = now + 250;
    const float k = menu::vibration_strength(); const bool want = k > 0 && ((motor && !menu_up) || now < taste);
    for (int h = 0; h < 2 && (want || on); h++) {
        XrHapticActionInfo i{ XR_TYPE_HAPTIC_ACTION_INFO }; i.action = act[A_BUZZ]; i.subactionPath = hand_path[h];
        if (want) { XrHapticVibration v{ XR_TYPE_HAPTIC_VIBRATION, nullptr, 60000000, XR_FREQUENCY_UNSPECIFIED, k }; const XrResult r = xrApplyHapticFeedback(ses, &i, reinterpret_cast<XrHapticBaseHeader*>(&v)); if (said < 2) { said++; LOGX("vibration at %.1f: %d", k, int(r)); } } else xrStopHapticFeedback(ses, &i);
    }
    on = want;
}
static void sound_place(bool world, const Head& h) {
    ArcadeXrEars e{}; e.on = world && menu::set.sound3d; e.ref = life() ? 4.5f : 0.95f;
    if (e.on) {      // (the loudspeakers: either side of the ring's middle as the player faces it; from inside the ring, its own two sides)
        const float dx = place_p[0] - h.x, dz = place_p[2] - h.z, n = std::hypot(dx, dz), half = 250 * place_s; float rx = std::cos(place_yaw), rz = -std::sin(place_yaw); if (n > half) { rx = -dz / n; rz = dx / n; }
        for (int s = 0; s < 2; s++) { const float o = s ? half : -half, x = dx + rx * o, z = dz + rz * o; e.at[s][0] = x * -h.fz + z * h.fx; e.at[s][1] = place_p[1] + 120 * place_s - h.y; e.at[s][2] = x * h.fx + z * h.fz; }
    }
    arcade_xr_ears(e);
}

// ---- matrices (row vectors, as the game's) ----------------------------------------------------------------------------
static bool inverse4(const float* m, float* o) {
    float a[4][8]; for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) { a[r][c] = m[r * 4 + c]; a[r][c + 4] = r == c; }
    for (int c = 0; c < 4; c++) {
        int p = c; for (int r = c + 1; r < 4; r++) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (std::fabs(a[p][c]) < 1e-9f) return false;
        if (p != c) for (int k = 0; k < 8; k++) std::swap(a[p][k], a[c][k]);
        const float d = a[c][c]; for (int k = 0; k < 8; k++) a[c][k] /= d;
        for (int r = 0; r < 4; r++) if (r != c) { const float f = a[r][c]; for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) o[r * 4 + c] = a[r][c + 4];
    return true;
}
static void eye_view(const XrPosef& p, float* o) {     // (the inverse of the eye's place)
    const float x = p.orientation.x, y = p.orientation.y, z = p.orientation.z, w = p.orientation.w;
    const float R[3][3] = { { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w) }, { 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w) }, { 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) } };
    const float t[3] = { p.position.x, p.position.y, p.position.z };
    for (int r = 0; r < 3; r++) { for (int c = 0; c < 3; c++) o[r * 4 + c] = R[r][c]; o[r * 4 + 3] = 0; }
    for (int c = 0; c < 3; c++) o[12 + c] = -(t[0] * R[0][c] + t[1] * R[1][c] + t[2] * R[2][c]);
    o[15] = 1;
}
static void eye_proj(const XrFovf& f, float* o) {
    const float l = std::tan(f.angleLeft), r = std::tan(f.angleRight), u = std::tan(f.angleUp), d = std::tan(f.angleDown), n = 0.05f, z = 120.0f; std::memset(o, 0, 64);
    o[0] = 2 / (r - l); o[5] = 2 / (u - d); o[8] = (r + l) / (r - l); o[9] = (u + d) / (u - d); o[10] = -z / (z - n); o[11] = -1; o[14] = -z * n / (z - n);
}
static bool persp_xf(const Xf& x) { return std::fabs(x.direct[3]) + std::fabs(x.direct[7]) + std::fabs(x.direct[11]) > 1e-6f; }

// ---- drawing ----------------------------------------------------------------------------------------------------------
struct ViewData { float vp[2][16]; float eyeclip[2][4]; float lo[4], hi[4], edge[4]; };
static_assert(sizeof(ViewData) == 208, "arcade_view_xr.vk.hlsl's XrViewData");
static_assert(sizeof(V) == 40, "the vertex layout");
static void bind_set(VkDescriptorSet s, const Buf& a, const Buf& b, const Buf& c) {
    const VkDescriptorBufferInfo bi[3] = { { a.b, 0, VK_WHOLE_SIZE }, { b.b, 0, VK_WHOLE_SIZE }, { c.b, 0, VK_WHOLE_SIZE } }; VkWriteDescriptorSet w[3]{};
    for (uint32_t i = 0; i < 3; i++) { w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = s; w[i].dstBinding = i; w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[i].pBufferInfo = &bi[i]; }
    vkUpdateDescriptorSets(dev, 3, w, 0, nullptr);
}
enum Which { EVERYTHING, HUD, WORLD, TRON };
static std::vector<uint8_t> whole;      // (per draw: flat, and over all of the picture -- a backdrop or a fade, which would hide the room behind the HUD)
static void find_whole(const Frame& f, const std::vector<float>& fm) {
    whole.assign(f.draws.size(), 0);
    for (size_t di = 0; di < f.draws.size(); di++) {
        const Draw& d = f.draws[di]; if (!d.count || d.count > 600 || d.target != 0) continue;
        float lo[2] = { 1e9f, 1e9f }, hi[2] = { -1e9f, -1e9f }; bool flat = true;
        for (u32 i = 0; i < d.count && flat; i++) {
            const V& v = f.v[f.idx[d.start + i]]; if (v.xf >= f.xf.size() || persp_xf(f.xf[v.xf])) { flat = false; break; }
            const float* m = &fm[size_t(v.xf) * 16]; const float w = v.x * m[3] + v.y * m[7] + v.z * m[11] + m[15]; if (std::fabs(w) < 1e-9f) { flat = false; break; }
            for (int c = 0; c < 2; c++) { const float q = (v.x * m[c] + v.y * m[4 + c] + v.z * m[8 + c] + m[12 + c]) / w; lo[c] = std::min(lo[c], q); hi[c] = std::max(hi[c], q); }
        }
        whole[di] = flat && lo[0] < -0.9f && hi[0] > 0.9f && lo[1] < -0.9f && hi[1] > 0.9f;
    }
}
static void draw_all(const Frame& f, Which which, float k, const Target& t) {
    const VkPipelineBindPoint G = VK_PIPELINE_BIND_POINT_GRAPHICS; const bool xr = which == WORLD; VkPipeline last = VK_NULL_HANDLE; const Gpu* lt = nullptr; int ls = -1;
    const VkViewport vp{ 0, 0, float(t.uw), float(t.uh), 0, 1 }; vkCmdSetViewport(fr->cb, 0, 1, &vp); const VkRect2D all{ { 0, 0 }, { t.uw, t.uh } }; vkCmdSetScissor(fr->cb, 0, 1, &all);
    vkCmdBindDescriptorSets(fr->cb, G, playout, 0, 1, xr ? &fr->set_w : &fr->set_f, 0, nullptr);
    const VkDeviceSize zero = 0; vkCmdBindVertexBuffers(fr->cb, 0, 1, &ring[cur_geo].vb.b, &zero); vkCmdBindIndexBuffer(fr->cb, ring[cur_geo].ib.b, 0, VK_INDEX_TYPE_UINT32);
    for (size_t di = 0; di < f.draws.size(); di++) {
        const Draw& d = f.draws[di]; if (!d.count || d.target != (which == TRON)) continue;
        if (which == HUD || which == WORLD) { const u32 x = f.v[f.idx[d.start]].xf; if ((x < f.xf.size() && persp_xf(f.xf[x])) != xr) continue; if (which == HUD && whole[di]) continue; }
        Tex sv = white;
        if (d.tex == -1) { if (which == TRON) continue; sv = tron_live ? tron_tex : video_tex; } else if (d.tex == -3) continue; else if (d.tex == -4) { if (!native_has) continue; sv = native_tex; }
        else if (d.tex >= 0 && d.tex < int(srvs.size()) && srvs[size_t(d.tex)]) sv = srvs[size_t(d.tex)];
        const VkPipeline p = xr && d.tex != -1 ? fixed_pipe(d) : pipe(xr, d.tex == -1, d.zmode, d.cull); if (!p) continue;
        if (p != last) { vkCmdBindPipeline(fr->cb, G, p); last = p; }
        if (sv.get() != lt) { vkCmdBindDescriptorSets(fr->cb, G, playout, 1, 1, &sv->set, 0, nullptr); lt = sv.get(); }
        const int si = (d.point ? 9 : 0) + (d.cms == 1 ? 1 : d.cms >= 2 ? 2 : 0) * 3 + (d.cmt == 1 ? 1 : d.cmt >= 2 ? 2 : 0);
        if (si != ls) { vkCmdBindDescriptorSets(fr->cb, G, playout, 2, 1, &sampler_sets[si], 0, nullptr); ls = si; }
        if (!xr) {
            const int l = std::max(0, int(d.sc[0] * float(t.w))), o = std::max(0, int(d.sc[1] * float(t.h))), r = std::min(int(t.w), int(d.sc[2] * float(t.w) + 0.99f)), b = std::min(int(t.h), int(d.sc[3] * float(t.h) + 0.99f));
            if (r <= l || b <= o) continue;
            const VkRect2D rc{ { l, o }, { uint32_t(r - l), uint32_t(b - o) } }; vkCmdSetScissor(fr->cb, 0, 1, &rc);
        }
        const struct { float blend, sx, sy, unused; uint32_t draw; } pc{ k, 1, 1, 0, uint32_t(di) };
        vkCmdPushConstants(fr->cb, playout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
        vkCmdDrawIndexed(fr->cb, d.count, 1, d.start, 0, 0);
    }
}
// The rings of light round his fists while he hulks up: hoops round the arm, sliding out past the knuckles as they widen
struct Halo { float at[3], r, n[3], wide, col[4]; }; static std::vector<Halo> halos; static VkPipeline halo_pipe_ = VK_NULL_HANDLE;
static void find_halos(bool on, const bool* ok, double t) {
    halos.clear(); if (!on || hulk.glow < 0.02f) return; float pm[16], ip[16]; place_matrix(pm); if (!inverse4(pm, ip)) return; const float per = 1 / place_s, g = hulk.glow; const float burst = float(std::clamp((hulk.t - hulk.full_at) / 600, 0.0, 1.0));
    for (int h = 0; h < 2; h++) if (ok[h]) {
        const XrPosef& P = fist[h].shown; const float kn[3] = { 0, -0.94f, -0.342f }; float d[3]; turned(P.orientation, kn, d);      // (from the elbow to the knuckles)
        auto hoop = [&](float along, float r, float wide, float a) { Halo o; const float w[3] = { P.position.x + d[0] * along, P.position.y + d[1] * along, P.position.z + d[2] * along }; for (int c = 0; c < 3; c++) { o.at[c] = w[0] * ip[c] + w[1] * ip[4 + c] + w[2] * ip[8 + c] + ip[12 + c]; o.n[c] = (d[0] * ip[c] + d[1] * ip[4 + c] + d[2] * ip[8 + c]) * place_s; }
            o.r = r * per; o.wide = wide; o.col[0] = 1; o.col[1] = 0.88f; o.col[2] = 0.42f; o.col[3] = std::clamp(a, 0.0f, 1.0f); if (o.col[3] > 0.01f) halos.push_back(o); };
        const float speed = 0.5f + 0.9f * g; static double at_ = 0; static float run = 0; if (at_ != t) { run = std::fmod(run + float(std::clamp(t - at_, 0.0, 100.0)) / 1000 * speed, 1.0f); at_ = t; }
        for (int i = 0; i < 3; i++) { const float p = std::fmod(run + float(i) / 3, 1.0f); hoop(-0.13f + 0.27f * p, 0.062f + 0.085f * p, 0.008f, g * std::sin(p * 3.1416f) * 0.95f); }
        if (hulk.on) hoop(-0.12f, 0.066f, 0.011f, g);      // (one that stays, round the wrist)
        if (burst < 1 && hulk.on) hoop(0.0f, 0.08f + 0.5f * burst, 0.02f, (1 - burst) * 1.2f);
    }
}
static void draw_halos() {
    if (halos.empty()) return;
    if (!halo_pipe_) { halo_pipe_ = build_pipe(true, false, 3, 0, nullptr, true); if (!halo_pipe_) return; }
    vkCmdBindPipeline(fr->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, halo_pipe_); for (const Halo& o : halos) { vkCmdPushConstants(fr->cb, playout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof o, &o); vkCmdDraw(fr->cb, 48 * 6, 1, 0, 0); }
}
static uint32_t acquire(Target& t) {
    uint32_t i = 0; XrSwapchainImageAcquireInfo a{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO }; xr_ok(xrAcquireSwapchainImage(t.sc, &a, &i), "acquire");
    XrSwapchainImageWaitInfo w{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION }; xr_ok(xrWaitSwapchainImage(t.sc, &w), "the picture's wait"); return i;
}
static void release(Target& t) { XrSwapchainImageReleaseInfo r{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO }; xr_ok(xrReleaseSwapchainImage(t.sc, &r), "release"); }
static void begin_pass(Target& t, uint32_t i, bool see_through) {
    VkClearValue cv[3]{}; cv[0].color.float32[3] = see_through ? 0.0f : 1.0f; cv[1].depthStencil = { 1, 0 };
    VkRenderPassBeginInfo b{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, t.rp, t.fb[i], { { 0, 0 }, { t.uw, t.uh } }, 3, cv }; vkCmdBeginRenderPass(fr->cb, &b, VK_SUBPASS_CONTENTS_INLINE);
}
static void begin_cb() {
    fr = &slots[frame_n % SLOTS];
    if (fr->sent) { vkWaitForFences(dev, 1, &fr->fence, VK_TRUE, UINT64_MAX); vkResetFences(dev, 1, &fr->fence); fr->sent = false; gpu_time(int(fr - slots)); }
    for (Buf& b : fr->old_bufs) { vkDestroyBuffer(dev, b.b, nullptr); vkFreeMemory(dev, b.m, nullptr); }
    fr->old_bufs.clear(); fr->old_tex.clear(); fr->up_off = 0; vkResetCommandBuffer(fr->cb, 0);
    VkCommandBufferBeginInfo b{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr }; vkBeginCommandBuffer(fr->cb, &b);
    if (gpu_q) { const uint32_t q = uint32_t(fr - slots) * 2; vkCmdResetQueryPool(fr->cb, gpu_q, q, 2); vkCmdWriteTimestamp(fr->cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, gpu_q, q); }
}
static void send_cb() {
    if (gpu_q) vkCmdWriteTimestamp(fr->cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu_q, uint32_t(fr - slots) * 2 + 1);
    vkEndCommandBuffer(fr->cb); VkSubmitInfo s{ VK_STRUCTURE_TYPE_SUBMIT_INFO }; s.commandBufferCount = 1; s.pCommandBuffers = &fr->cb;
    fr->sent = vk_ok(vkQueueSubmit(queue, 1, &s, fr->fence), "a submit"); frame_n++;
}
static void start_passthrough() {
    if (!pass_ext) { LOGX("no XR_FB_passthrough: blend mode %d", int(blend_mode)); return; }
    XrPassthroughCreateInfoFB c{ XR_TYPE_PASSTHROUGH_CREATE_INFO_FB, nullptr, XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB };
    if (!xr_ok(xrf<PFN_xrCreatePassthroughFB>("xrCreatePassthroughFB")(ses, &c, &pass), "passthrough")) return;
    XrPassthroughLayerCreateInfoFB l{ XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB, nullptr, pass, XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB, XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB };
    if (!xr_ok(xrf<PFN_xrCreatePassthroughLayerFB>("xrCreatePassthroughLayerFB")(ses, &l, &pass_layer), "the passthrough layer")) pass_layer = XR_NULL_HANDLE; else LOGX("passthrough on");
}
static void poll() {
    XrEventDataBuffer e{ XR_TYPE_EVENT_DATA_BUFFER };
    while (xrPollEvent(xri, &e) == XR_SUCCESS) {
        if (e.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const XrSessionState s = reinterpret_cast<XrEventDataSessionStateChanged*>(&e)->state; state = int(s); LOGX("session state %d", int(s));
            if (s == XR_SESSION_STATE_READY) { XrSessionBeginInfo b{ XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO }; running = xr_ok(xrBeginSession(ses, &b), "xrBeginSession"); }
            else if (s == XR_SESSION_STATE_STOPPING) { running = false; xrEndSession(ses); }
            else if (s == XR_SESSION_STATE_EXITING || s == XR_SESSION_STATE_LOSS_PENDING) { running = false; SDL_Event q{}; q.type = SDL_QUIT; SDL_PushEvent(&q); }
        }
        e = { XR_TYPE_EVENT_DATA_BUFFER };
    }
}
static std::atomic<bool> away{ false };        // (the session has stopped: headset off, another app in front, or quitting)
static std::atomic<int> exit_state_{ 0 };      // (1: exit asked, 2: parked)
static void at_exit() { exit_state_ = 1; for (int i = 0; i < 200 && exit_state_ != 2; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5)); Gpu::exiting = true; }

// (calibration, NM_XR_PROBE=1: what the world's draws cover, in game units)
// (the wrestlers are where the six-man engine keeps them: SIXA_80159990 + 8, mod/src/arcade.h) NM_XR_PROBE: where the first two wrestlers stand and which way the stick goes, 4 times a second (NM_XR_PROBE=2: the second doesn't fight, to test with)
static void probe_strike() {      // (a test: which move each strong strike is)
    static const bool on = env_f("NM_XR_PROBE", 0) != 0; static int was; const Me m = find_me(); if (!on || !m.ok) return; const int id = int16_t(ram_h(MEN + MAN * u32(m.slot) + 0x30A)), key = m.state == 35 && int(ram_w(MEN + MAN * u32(m.slot) + 0x18)) > 0 ? id : 0;
    if (key != was) { was = key; if (key) fprintf(stderr, "[strong] who %d, hand %d, move %d\n", int(ram_h(MEN + MAN * u32(m.slot) + 0xA0)), int(strong_hand), key); }
}
static void probe_out(double now) {      // (a test, NM_XR_OUT: every so many seconds the player's man is put on the floor outside, as the mod's own qa_players_out_step does)
    static const double every = env_f("NM_XR_OUT", 0) * 1000; static double next = -1; static int was = -1; if (every <= 0) return; const Me m = find_me(); if (!m.ok) { was = -1; return; } if (m.slot != was || next < 0) { was = m.slot; next = now + every; }
    if (now < next || m.state != 1 || !(ram_h(MEN + MAN * u32(m.slot) + 0x82) & 1)) return; next = now + every; const u32 w = MEN + MAN * u32(m.slot); auto put = [](u32 a, float v) { std::memcpy(::g_ww_rdram + a, &v, 4); };
    const float z = m.z < 0 ? -330.0f : 330.0f; put(w + 0x104, z); put(w + 0x128, z); put(w + 0x100, 0); put(w + 0x124, 0); for (u32 k = 0x12C; k <= 0x15C; k += 12) { put(w + k + 8, z); put(w + k + 4, 0); } const uint16_t four = 4; std::memcpy(::g_ww_rdram + ((w + 0x82) ^ 2u), &four, 2); LOGX("a test: man %d put outside", m.slot);
}
static void probe_ref() {      // (a test, NM_XR_REF: as a pin begins the referee is put beside it; see below)
    static const int on = int(env_f("NM_XR_REF", 0)); if (!on) return; const Me me = find_me(); if (!is_ref(me)) return; static int was = -1;
    if (on > 1) {      // (2, 3: the man in slot 0, 1 worn down, late in the match, so that the computer pins him, and he stays down. 12, 13: he kicks out after 3 s)
        const u32 w = MEN + MAN * u32((on - 2) % 10); auto put = [](u32 at, uint16_t x) { std::memcpy(const_cast<uint8_t*>(::g_ww_rdram) + (at ^ 2u), &x, 2); };
        put(w + 0xAA, 5); put(w + 0xAE, 20); { const u32 o = MEN + MAN * u32(1 - (on - 2) % 10); put(o + 0x8C, uint16_t(ram_h(o + 0x8C) | 4)); }      // (& 4: he pins him whenever he's down, ai_try_pin)
        const uint32_t late = 14; std::memcpy(const_cast<uint8_t*>(::g_ww_rdram) + 0x16B930, &late, 4); if (ref.cover >= 0 && (on < 10 || was < 0)) put(w + 0xB4, on < 10 ? 300 : 90);
    }
    if (ref.cover >= 0 && was < 0 && me.state == 1) { const u32 w = MEN + MAN * u32(me.slot), o = MEN + MAN * u32(ref.cover); const float x = ram_f(o + 0x120), z = ram_f(o + 0x128), gx = x + (x > 0 ? -95.0f : 95.0f); uint8_t* r = const_cast<uint8_t*>(::g_ww_rdram); std::memcpy(r + w + 0xFC, &gx, 4); std::memcpy(r + w + 0x104, &z, 4); std::memcpy(r + w + 0x120, &gx, 4); std::memcpy(r + w + 0x128, &z, 4); fp.last.ok = false; fprintf(stderr, "[xr] a test: the referee put beside the pin\n"); }
    static const bool ropes = env_f("NM_XR_ROPES", 0) != 0;      // (NM_XR_ROPES: every pin counts as touching the ropes)
    if (ropes && ref.cover >= 0) { const u32 b = MEN + MAN * u32(ref.cover) + 0x9C; const uint16_t f = uint16_t(ram_h(b)); if (!(f & 0x1F)) { const uint16_t x = f | 0x100; std::memcpy(const_cast<uint8_t*>(::g_ww_rdram) + (b ^ 2u), &x, 2); } }
    was = ref.cover;
}
static void probe_men(const XrVector2f& in, const XrVector2f& out, double now) {     probe_strike(); probe_ref();
    probe_out(now);
    static const int on = int(env_f("NM_XR_PROBE", 0)); static double next; uint8_t* m = ::g_ww_rdram; if (!on || !m) return;
    auto at = [&](int k, u32 o) { float q; std::memcpy(&q, m + 0x17FEF8u + 0x358u * u32(k) + o, 4); return q; };
    if (on == 3) { const int32_t none = 3; std::memcpy(m + 0x54B7A4u, &none, 4); std::memcpy(m + 0x189D14u, &none, 4); m[(0x17FEF8u + 0x358u + 0xE1u) ^ 3u] &= uint8_t(~8u); }      // (the other man: a player whose controller isn't there, so he just stands)
    if (on == 2) for (u32 k = 0; k < 2; k++) m[(0x17FEF8u + 0x358u * k + 0xE1u) ^ 3u] &= uint8_t(~8u);
    // (each N64 button as the game reads it: OSContPad, mod/NOTES.md)
    static uint32_t held = ~0u; uint16_t n64; std::memcpy(&n64, m + (0x63350u ^ 2u), 2); const uint32_t all = uint32_t(n64) << 16 | uint32_t(m[0x63352u ^ 3u]) << 8 | m[0x63353u ^ 3u];
    if (all != held) { held = all; fprintf(stderr, "[n64] buttons %04X stick %d %d\n", n64, int(int8_t(all >> 8)), int(int8_t(all))); }
    if (now < next) return; next = now + 250;
    fprintf(stderr, "[men] stick %.2f %.2f -> %.2f %.2f | 1: %.0f %.0f %.0f | 2: %.0f %.0f %.0f\n", in.x, in.y, out.x, out.y, at(0, 0xF4), at(0, 0xF8), at(0, 0xFC), at(1, 0xF4), at(1, 0xF8), at(1, 0xFC)); fflush(stderr);
}
static void probe(const Frame& f, const std::vector<float>& wm, double now) {
    static const bool on = env_f("NM_XR_PROBE", 0) != 0; static double next; if (!on || now < next) return; next = now + 5000;
    for (const Draw& d : f.draws) {
        if (!d.count || d.target) continue;
        const u32 x0 = f.v[f.idx[d.start]].xf; if (x0 >= f.xf.size() || !persp_xf(f.xf[x0])) continue;
        float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
        for (u32 i = 0; i < d.count; i++) { const V& v = f.v[f.idx[d.start + i]]; const float* m = &wm[size_t(v.xf) * 16]; for (int c = 0; c < 3; c++) { const float q = v.x * m[c] + v.y * m[4 + c] + v.z * m[8 + c] + m[12 + c]; lo[c] = std::min(lo[c], q); hi[c] = std::max(hi[c], q); } }
        fprintf(stderr, "[probe] tex %d z %d tris %u x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f\n", d.tex, d.zmode, d.count / 3, lo[0], hi[0], lo[1], hi[1], lo[2], hi[2]);
    }
    fprintf(stderr, "[probe] end\n"); fflush(stderr);
}

static void take_update(Frame& f) {      // a new game update: its pictures, points and triangles
    for (NewTex& n : f.fresh) { const size_t id = size_t(n.id); if (srvs.size() <= id) srvs.resize(id + 1); if (srvs[id]) fr->old_tex.push_back(srvs[id]); srvs[id] = make_tex(n.w, n.h, n.rgba.data()); }
    for (int id : f.dead) if (size_t(id) < srvs.size() && srvs[size_t(id)]) { fr->old_tex.push_back(srvs[size_t(id)]); srvs[size_t(id)].reset(); }
    f.fresh.clear(); f.dead.clear();
    cur_geo = (cur_geo + 1) % int(RING); Geo& G = ring[cur_geo];      // (4 sets, at most one new a picture, 2 pictures in flight: the oldest is free)
    grow(G.vb, f.v.size() * sizeof(V), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT); grow(G.ib, f.idx.size() * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    if (!f.v.empty()) std::memcpy(G.vb.p, f.v.data(), f.v.size() * sizeof(V));
    if (!f.idx.empty()) std::memcpy(G.ib.p, f.idx.data(), f.idx.size() * 4);
    if (f.video.size() == 64u * 32u) fill(*video_tex, f.video.data());
}
static void take_video() {
    const auto pic = arcade_media_video_picture(); if (!pic) { native_has = false; return; }
    if ((pic->serial == native_serial && native_has) || pic->width <= 0 || pic->rgba.size() < size_t(pic->width) * size_t(pic->height) * 4) return;
    if (!native_tex || native_tex->w != u32(pic->width) || native_tex->h != u32(pic->height)) { if (native_tex) fr->old_tex.push_back(native_tex); native_tex = new_tex(u32(pic->width), u32(pic->height), 1); }
    if (native_tex) { fill(*native_tex, pic->rgba.data()); native_serial = pic->serial; native_has = true; }
}

// ---- the ragdoll playground --------------------------------------------------------------------------------------------
// The menu's Playground, first person, in any match. The other men are the game's (they fight, or only stand) until the player takes hold of
// one or hits him. Then he's a ragdoll (arcade_xr_doll.h): on his feet, only what's held or hit gives way; lifted, thrown or hit hard, all of him. And what the game draws him from goes where the physics has it, until he's back on his feet.
// Meanwhile the game has him standing with nobody playing him, out of anyone's reach, and lying (49) once he lies still, where he does: what's
// done to him then (a pin) is the game's own again. (doll_order, arcade_xr_doll_wants; lifted.cpp does it on the game's thread.)
namespace doll = arcade_xr_doll;
static struct Puppet { doll::Doll d; uint16_t who = 0; bool ok = false, moved = false, low = false, down = false, taken = false; float at[2]{}, yaw = 0, fell = 0; double landed = 0, downed = 0; int ref[doll::PARTS]{}; std::vector<std::pair<int, int>> parts, shadows; } puppet[6];
static struct { bool shut = false, close = false; doll::V3 p[8]{}; double t[8]{}; int n = 0; doll::V3 r[8]{}, e[8]{}, was[3]{}; bool armed = true, has = false; float peak = 0, peak_e = 0; double hit = 0; } play_hand[2]; static std::atomic<int> doll_cost[6], doll_sound[6]; static doll::V3 play_eye; static float play_run = 0, play_ran = 0; static double ran_at = 0; static float play_gold = 0; static uint32_t kept_in[6]{}; static bool in_ok[6]{}; static bool kept_cpu[6];
static std::mutex doll_mtx; static struct { int want = 0; bool put = false, low = false, face_down = false; float x = 0, z = 0; int turn = -1, taken = 0; } doll_order[6];      // (what the game's thread is to do with each man: see lifted.cpp)
// (the states two men are in together)
static bool tied(int s) { return s == 11 || s == 12 || s == 28 || (s >= 17 && s <= 20) || (s >= 54 && s <= 75) || (s >= 81 && s <= 96) || (s >= 99 && s <= 106) || (s >= 127 && s <= 133) || s == 136 || s == 137 || s == 151 || s == 152 || s == 156 || s == 157 || s == 160 || s == 161; }
static bool play_can(int k, const Me& me) {      // (whether the player can lay hands on him now: not while the two are in a move together, nor on his way in, on a ladder, over the ropes)
    const Me o = man_at(k); if (!o.ok) return false; if (tied(o.state)) { const u32 his = ram_w(MEN + MAN * u32(k) + 8), mine = ram_w(MEN + MAN * u32(me.slot) + 8); return !(tied(me.state) && (int(his) == me.slot || int(mine) == k)); }
    return (o.state >= 1 && o.state <= 8) || (o.state >= 23 && o.state <= 27) || o.state == 29 || o.state == 30 || (o.state >= 34 && o.state <= 53) || (o.state >= 76 && o.state <= 80) || o.state == 97 || o.state == 98 || (o.state >= 107 && o.state <= 109) || o.state == 126 || o.state == 150 || o.state == 153 || o.state == 158 || o.state == 159 || o.state == 165 || o.state == 9 || (o.state >= 31 && o.state <= 33);
}
static void play_deaf(int k, bool deaf);
static void play_stop() {
    { std::lock_guard<std::mutex> l(doll_mtx); for (auto& o : doll_order) o = {}; } play_quiet = true;
    for (int k = 0; k < 6; k++) play_deaf(k, false);
    for (int k = 0; k < 6; k++) { puppet[k] = {}; if (kept_cpu[k] && ::g_ww_rdram) ::g_ww_rdram[(MEN + MAN * u32(k) + 0xE9u) ^ 3u] |= 8; kept_cpu[k] = false; }
    if (play_on) LOGX("the ragdoll is off"); play_on = false; for (auto& q : play_hand) q = {}; gold = play_gold = 0;
}
// The controller the match reads for a man (0x80189D10; 0 for the computer's men, which reads all the controllers at once: a man who's neither played by the computer nor given
// one that isn't there does what the player does)
static void play_deaf(int k, bool deaf) {
    const u32 at = 0x189D10u + 4u * u32(k); if (!::g_ww_rdram) return;
    if (deaf) { const u32 p = ram_w(at), none = 3; if (p != none) { kept_in[k] = p; in_ok[k] = true; std::memcpy(::g_ww_rdram + at, &none, 4); } } else if (in_ok[k]) { std::memcpy(::g_ww_rdram + at, &kept_in[k], 4); in_ok[k] = false; }
}
// (His number in the match's set-up, 0x8054B7A0, stays as it is: the match doesn't read it, but a Royal Rumble gives its next man only to a place it says is the computer's: mod/src/logic.c, rr_cpu)
static void play_men(const Me& me) {      // (a man being handled is played by a controller that isn't there, so he just stands; after it by whoever played him before)
    for (int k = 0; k < 6; k++) {
        const u32 role = (MEN + MAN * u32(k) + 0xE9u) ^ 3u; if (k == me.slot) { play_deaf(k, false); kept_cpu[k] = false; continue; } if (!man_at(k).ok) { play_deaf(k, false); if (kept_cpu[k]) ::g_ww_rdram[role] |= 8; kept_cpu[k] = false; continue; }      // (gone, out of a Royal Rumble: the next man's place is the computer's)
        int want; { std::lock_guard<std::mutex> l(doll_mtx); want = doll_order[k].want; }
        if (menu::set.play == 3) want = 1;      // (they only stand there)
        play_deaf(k, want != 0);
        if (!want) { if (kept_cpu[k]) ::g_ww_rdram[role] |= 8; kept_cpu[k] = false; continue; }
        if (::g_ww_rdram[role] & 8) { kept_cpu[k] = true; ::g_ww_rdram[role] &= uint8_t(~8u); }
    }
}
static void find_puppets(const Frame& f) {      // (once for each game update: which drawn thing is which part of whom)
    static const int8_t PART[28] = { -1, 0, 0, 1, -1, 2, 4, 3, 5, 11, 11, 10, 9, 7, 6, 8, 13, 14, 14, 12, 2, -1, 0, 0, 1, 0, -1, -1 };      // (by bone: 1 2 22 23 25 the middle, 3 24 the chest, 5 20 the head..)
    static std::unordered_map<u32, int> whose; whose.clear(); const int me = find_me().slot;
    for (int k = 0; k < 6; k++) { Puppet& P = puppet[k]; P.parts.clear(); P.shadows.clear(); for (int& r : P.ref) r = -1; P.ok = false; if (k == me || !man_at(k).ok) continue;
        for (u32 b = 0; b < 48; b++) { u32 d = ram_w((b < 28 ? 0x4EBDC0u + 0x1810u * u32(k) + 0xDCu * b : 0x4B9EE0u + 0x1130u * u32(k) + 0xDCu * (b - 28)) + 0x14u); for (int g = 0; g < 6 && d >= 0x80000400u && d < 0x80800000u; g++) { whose[d & 0x1FFFFFFFu] = k * 256 + int(b) + (g ? 128 : 0); d = ram_w((d & 0x1FFFFFFFu) + 8); } } }
    static std::vector<std::array<int, 3>> all; all.clear();
    for (size_t i = 0; i < f.xf.size(); i++) { const Xf& x = f.xf[i]; if (x.target != 0 || x.kind != 1 || (x.key >> 32 & 255) != 1) continue; const auto it = whose.find(u32(x.key) & 0x1FFFFFFFu); if (it == whose.end()) continue; const int k = it->second / 256, b = it->second & 127; all.push_back({ int(i), k, b }); if (b < 28 && PART[b] >= 0 && (puppet[k].ref[PART[b]] < 0) && !(it->second & 128)) puppet[k].ref[PART[b]] = int(i); }
    { static const bool say = env_f("NM_XR_PROBE", 0) != 0; static int was[6]; if (say) for (int k = 0; k < 6; k++) if (k != me && man_at(k).ok) { int gone = 0; for (int i = 0; i < doll::PARTS; i++) if (puppet[k].ref[i] < 0) gone |= 1 << i; if (gone != was[k]) { was[k] = gone; int n = 0, odd = 0; for (const auto& a : all) n += a[1] == k; for (const Xf& x : f.xf) { const auto it = whose.find(u32(x.key) & 0x1FFFFFFFu); if (it != whose.end() && it->second / 256 == k && (x.target != 0 || x.kind != 1)) odd++; } fprintf(stderr, "[doll] man %d, state %d: parts gone %04X, %d drawn, %d drawn oddly\n", k, man_at(k).state, gone, n, odd); } } }
    float M[6][doll::PARTS][16]; for (int k = 0; k < 6; k++) { Puppet& P = puppet[k]; P.ok = true; for (int i = 0; i < doll::PARTS; i++) if (P.ref[i] < 0) P.ok = false; else put_together(f.xf[size_t(P.ref[i])].b, f.xf[size_t(P.ref[i])].b, 1, M[k][i]); }
    for (const auto& a : all) { Puppet& P = puppet[a[1]]; if (!P.ok) continue; float m[16]; const Xf& x = f.xf[size_t(a[0])]; put_together(x.b, x.b, 1, m); int best = 0; float least = 1e9f;      // (each thing with the part it moves with: what joins two parts has the turn of one of them)
        for (int i = 0; i < doll::PARTS; i++) { float d = 0; if (a[2] >= 28) { const doll::V3 c = doll::SHAPE[i].mid; const float* R = M[a[1]][i]; d = std::hypot(c.x * R[0] + c.y * R[4] + c.z * R[8] + R[12] - m[12], c.x * R[2] + c.y * R[6] + c.z * R[10] + R[14] - m[14]); } else for (int q = 0; q < 15; q++) d += std::fabs(m[q] - M[a[1]][i][q]) * (q < 12 ? 30.0f : 1.0f); if (d < least) { least = d; best = i; } }
        (a[2] >= 28 ? P.shadows : P.parts).push_back({ a[0], best }); }
}
static void play_place(int k, float x, float z, int turn = -1) {      // (the game's told where he is)
    Puppet& P = puppet[k]; P.moved = true; P.at[0] = x; P.at[1] = z; std::lock_guard<std::mutex> l(doll_mtx); auto& o = doll_order[k]; o.put = true; o.x = -x; o.z = z; o.low = P.low; if (turn >= 0) o.turn = turn;
}
static const int LIE_TURN[2] = { int(env_f("NM_XR_LIE0", 2048)), int(env_f("NM_XR_LIE1", 0)) };      // (from the way his head points to the facing the game has him lying with: on his back, on his front)
static int game_turn(float dx, float dz) { return int(std::lround(std::atan2(-dx, dz) * 4096 / 6.2831853f)) & 4095; }      // (a way in the arena as the game has a man's facing: its x runs the other way)
static void play_spot(int k, float& x, float& z) {      // (where he can stand or lie, near where the ragdoll is)
    Puppet& P = puppet[k]; const doll::V3 mid = P.d.p[0]; x = mid.x / LIFE; z = mid.z / LIFE; P.low = !(std::fabs(x) < 280 && std::fabs(z) < 280 && mid.y > 80 * LIFE); if (!P.low) { x = std::clamp(x, -200.0f, 200.0f); z = std::clamp(z, -200.0f, 200.0f); } else { float& far_ = std::fabs(x) > std::fabs(z) ? x : z; far_ = std::copysign(std::clamp(std::fabs(far_), 325.0f, 430.0f), far_); x = std::clamp(x, -430.0f, 430.0f); z = std::clamp(z, -430.0f, 430.0f); }
}
static bool play_holds() { for (auto& P : puppet) if (P.d.held()) return true; return false; }
static void play_draw(const Frame& f, std::vector<float>& wm, std::vector<float>& fm, const float* vp, const Hands& raw, const Head& head, double now, bool frozen) {
    static double was = 0; const float dt = frozen || now - was > 200 || now <= was ? 0.0f : float(now - was) / 1000; was = now; static const bool say = env_f("NM_XR_PROBE", 0) != 0; static double next; const bool tell = say && now > next; if (tell) next = now + 100;
    float pm[16], ip[16]; place_matrix(pm); if (!inverse4(pm, ip)) return; auto to_ring = [&](float x, float y, float z) { return doll::V3{ x * ip[0] + y * ip[4] + z * ip[8] + ip[12], x * ip[1] + y * ip[5] + z * ip[9] + ip[13], x * ip[2] + y * ip[6] + z * ip[10] + ip[14] }; };
    const doll::V3 eye = to_ring(head.x, head.y, head.z); static const float RISE[3] = { 1.7f, 0.9f, 0.4f }, FLY[3] = { 1.0f, 1.6f, 2.6f }; float T[6][doll::PARTS][16]; doll::V3 at[2], speed[2]; const Me me = find_me(); const bool power = play_power(); static double able_at = -1e9; if (one_of(me.state, { 1, 2, 3, 4, 9, 34, 35, 48, 76, 78, 107, 126, 150 }) && !(me.whipped && (me.state == 3 || me.state == 4))) able_at = now;      // (the mark of a whip stays on him after it, till he next runs)
    const bool able = now - able_at < (hulk.on ? 140 : 1); play_able = able;      // (not while he's hit, held or down. A blow he shrugs off shows for a moment)
    {   // (a turn or a jump of the player's isn't his hands' speed)
        static float yaw_ = 0; const doll::V3 e = eye * LIFE; if (std::fabs(wrap(place_yaw - yaw_)) > 0.2f || doll::len(e - play_eye) > 0.35f) for (auto& q : play_hand) { q.n = 0; q.has = false; q.peak = q.peak_e = 0; } else if (dt > 0) { static float far_ = 0, long_ = 0; const doll::V3 g = e - play_eye; far_ += std::hypot(g.x, g.z); long_ += dt; if (long_ > 0.06f) { play_run += (far_ / long_ - play_run) * 0.6f; far_ = long_ = 0; if (play_run >= play_ran || now - ran_at > 250) { play_ran = play_run; ran_at = now; } } } yaw_ = place_yaw; play_eye = e; }
    doll::V3 fist_v[2], elbow_v[2], on_arm[2][3];      // (the player's real hands and elbows, running and all: how hard a blow is; and where the arm that's drawn has its knuckles, forearm and elbow)
    for (int h = 0; h < 2; h++) if (raw.seen[h]) { auto& q = play_hand[h]; const float at_[3] = { -0.05f, 0.13f, 0.25f }; for (int i = 0; i < 3; i++) { const float l[3] = { 0, at_[i], 0 }; float o[3]; turned(fist[h].shown.orientation, l, o); const XrVector3f& s = fist[h].shown.position; on_arm[h][i] = to_ring(s.x + o[0], s.y + o[1], s.z + o[2]) * LIFE; }
        if (dt <= 0) continue; const XrVector3f& s = raw.pose[h].position; const float l[3] = { 0, 0.25f, 0 }; float o[3]; turned(raw.pose[h].orientation, l, o); q.r[q.n % 8] = to_ring(s.x, s.y, s.z) * LIFE; q.e[q.n % 8] = to_ring(s.x + o[0], s.y + o[1], s.z + o[2]) * LIFE; int k = q.n - 1; while (k > 0 && k > q.n - 6 && now - q.t[k % 8] < 38) k--; if (k >= 0 && now - q.t[k % 8] > 10 && now - q.t[k % 8] < 140) { const float s_ = 1000 / float(now - q.t[k % 8]); fist_v[h] = (q.r[q.n % 8] - q.r[k % 8]) * s_; elbow_v[h] = (q.e[q.n % 8] - q.e[k % 8]) * s_; if (doll::len(fist_v[h]) > 18) fist_v[h] = elbow_v[h] = {}; } }
    for (int h = 0; h < 2; h++) { auto& q = play_hand[h]; const XrVector3f& s = fist[h].shown.position; at[h] = to_ring(s.x, s.y, s.z) * LIFE; if (!raw.seen[h]) { q.n = 0; continue; } if (dt > 0) { q.p[q.n % 8] = at[h]; q.t[q.n % 8] = now; q.n++; } int k = q.n - 1; while (k > 0 && k > q.n - 8 && now - q.t[k % 8] < 65) k--; if (q.n > 1 && now - q.t[k % 8] > 20) speed[h] = (at[h] - q.p[k % 8]) * (1000 / float(now - q.t[k % 8])); if (doll::len(speed[h]) > 16) speed[h] = {}; }
    for (int k = 0; k < 6; k++) if (const uint16_t who = ram_h(MEN + MAN * u32(k) + 0xA0); who != puppet[k].who) { puppet[k].d = {}; puppet[k].moved = puppet[k].down = puppet[k].taken = false; puppet[k].who = who; std::lock_guard<std::mutex> l(doll_mtx); doll_order[k] = {}; }      // (another man in his place: the next in a Royal Rumble)
    for (int k = 0; k < 6; k++) {
        Puppet& P = puppet[k]; if (!P.ok) continue; bool there = true; for (int i = 0; i < doll::PARTS && there; i++) if ((there = size_t(P.ref[i]) * 16 + 16 <= wm.size())) std::memcpy(T[k][i], &wm[size_t(P.ref[i]) * 16], 64); if (!there) { P.ok = false; continue; }
        if (tell && man_at(k).state == 49) { const doll::V3 a = doll::SHAPE[0].mid, b = doll::SHAPE[2].mid; float q[2][2]; for (int i = 0; i < 2; i++) { const float* R = T[k][i ? 2 : 0]; const doll::V3 m = i ? b : a; q[i][0] = m.x * R[0] + m.y * R[4] + m.z * R[8] + R[12]; q[i][1] = m.x * R[2] + m.y * R[6] + m.z * R[10] + R[14]; }
            fprintf(stderr, "[lie] man %d: head %d, facing %d, front %.2f, middle %.0f %.0f, place %.0f %.0f, timer %d\n", k, game_turn(q[1][0] - q[0][0], q[1][1] - q[0][1]), int(ram_w(MEN + MAN * u32(k) + 0x10C)) & 4095, T[k][1][9], q[0][0], q[0][1], man_at(k).x, man_at(k).z, int(int16_t(ram_h(MEN + MAN * u32(k) + 0xB4)))); }
        if (P.moved) {      // (where he got up, facing the player: the game's own pose, put there)
            const doll::V3 c = doll::SHAPE[0].mid; const float* R = T[k][0]; const float x = c.x * R[0] + c.y * R[4] + c.z * R[8] + R[12], z = c.x * R[2] + c.y * R[6] + c.z * R[10] + R[14]; const float want = wrap(std::atan2(eye.x - P.at[0], eye.z - P.at[1]) - std::atan2(eye.x - x, eye.z - z)); P.yaw = wrap(P.yaw + wrap(want - P.yaw) * std::min(1.0f, dt * 5));
            const float co = std::cos(P.yaw), si = std::sin(P.yaw), O[16] = { co, 0, -si, 0, 0, 1, 0, 0, si, 0, co, 0, P.at[0] - (x * co + z * si), (P.low ? 0.0f : 90.0f) - (man_at(k).y > 45 ? 90.0f : 0.0f), P.at[1] - (-x * si + z * co), 1 }; for (auto& m : T[k]) { float o[16]; mul4(m, O, o); std::memcpy(m, o, 64); }
        }
        P.d.w.unit = LIFE; P.d.rise_time = RISE[menu::set.rise]; P.d.throw_far = FLY[menu::set.fling]; P.d.lift_at = eye.y * LIFE - 0.42f; { const u32 w = MEN + MAN * u32(k); const float full = float(int16_t(ram_h(w + 0xAC))), has_ = float(int16_t(ram_h(w + 0xAA))); P.d.lie = 0.9f + (full > 0 ? std::clamp(1 - has_ / 125, 0.0f, 1.0f) * 5 : 0.0f); } P.d.target(T[k]);      // (the more hurt, the longer he lies)
    }
    bool any = false; for (int h = 0; h < 2; h++) {
        auto& q = play_hand[h]; const bool shut = raw.seen[h] && raw.grip[h] > (q.shut ? 0.35f : 0.55f) && !(arm.on && arm.hand == h), closes = shut && !q.shut; q.shut = shut; int who = -1, part_ = 0; doll::V3 on; float best = 0.10f; bool holds = false;
        for (int k = 0; k < 6; k++) if (!puppet[k].ok && !shut && puppet[k].d.hand[h].holds) { LOGX("let go of man %d, who's not to be seen", k); puppet[k].d.hand[h].speed = {}; puppet[k].d.let_go(h); } else if (puppet[k].ok) { doll::Doll& d = puppet[k].d; if (!able) { if (d.hand[h].holds) { LOGX("he loses his hold, state %d", me.state); d.hand[h].speed = {}; d.let_go(h); } continue; } if (d.phase == doll::STANDS && !play_can(k, me)) continue; if (d.hand[h].holds) { holds = true; d.hand[h].at = at[h]; d.hand[h].speed = speed[h]; if (!shut) { const float go_ = doll::len(speed[h]); LOGX("he's let go, %s hand, %.1f m/s", h ? "right" : "left", go_); d.let_go(h); holds = false; if (hulk.on && d.phase == doll::LIMP && !d.held() && go_ > 1.4f) hulk_end("a throw"); } continue; } int i; doll::V3 o; const float r = d.reach(at[h], i, o); if (r < best) { best = r; who = k; part_ = i; on = o; } }
        if (!power) who = -1; if (!holds && who >= 0 && closes && !frozen) { puppet[who].d.take(h, part_, on, at[h]); holds = true; LOGX("man %d taken hold of, %s hand, by part %d, %.2f m off", who, h ? "right" : "left", part_, best); fist_buzz(h, 0.9f, 70); }
        if (who >= 0 && !holds && !shut && !q.close) fist_buzz(h, 0.3f, 25); q.close = who >= 0; any |= holds;
    }
    for (int h = 0; h < 2; h++) {      // (blows: the fist, or anywhere on the forearm; once, till it comes away or slows)
        auto& q = play_hand[h]; if (!raw.seen[h] || dt <= 0 || frozen) { q.has = false; continue; } const float down_ = std::exp(-dt / 0.05f); q.peak = std::max(doll::len(fist_v[h]), q.peak * down_); q.peak_e = std::max(doll::len(elbow_v[h]), q.peak_e * down_); bool holds = false; for (auto& P : puppet) holds |= P.ok && P.d.hand[h].holds;
        int who = -1, part_ = 0, where = 0; float near_ = 1e9f; doll::V3 on; for (int k = 0; k < 6 && !holds && able && power && !hulk.shaking && !(arm.on && arm.hand == h); k++) if (puppet[k].ok && (puppet[k].d.phase != doll::STANDS || play_can(k, me))) for (int i = 0; i < 3; i++) for (int s = 1; s <= 3; s++) { const doll::V3 a = q.has ? q.was[i] : on_arm[h][i], p = a + (on_arm[h][i] - a) * (float(s) / 3); int b; doll::V3 o; const float r = puppet[k].d.reach(p, b, o) - (i ? 0.045f : 0.055f); if (r < near_ && (near_ > 0 || i < where)) { near_ = r; who = k; part_ = b; where = i; on = p; } }
        for (int i = 0; i < 3; i++) q.was[i] = on_arm[h][i]; q.has = true; if (tell && near_ < 0.4f) fprintf(stderr, "[arm] %.0f %s: %.2f m from man %d's part %d, %s, %.1f and %.1f m/s, running %.1f%s\n", now, h ? "right" : "left", near_, who, part_, where ? "forearm" : "fist", q.peak, q.peak_e, play_run, q.armed ? "" : ", used"); const doll::V3 v = where ? (fist_v[h] + elbow_v[h]) * 0.5f : fist_v[h]; float force = where ? (q.peak + q.peak_e) * 0.5f * 1.2f : q.peak; const bool out_ = play_ran > 2.8f && on_arm[h][0].y > eye.y * LIFE - 0.45f && std::hypot(on_arm[h][0].x - eye.x * LIFE, on_arm[h][0].z - eye.z * LIFE) > 0.4f; const float far_reach = out_ ? 0.15f : 0.0f;      // (running with that arm held out)
        if (out_) force = std::max(force, play_ran) + play_ran * 0.85f * menu::hard_punch() / 4.6f; else if (play_run > 2.8f && force > 2.2f) force += play_run * 0.85f * menu::hard_punch() / 4.6f;      // (his whole weight behind it. The game stops him half a metre from the man he runs into, short of an arm held out to the side: that arm reaches further, and the last quarter of a second of the run counts)
        if (holds) { q.armed = false; continue; } if (near_ > far_reach + 0.09f || (now - q.hit > 350 && doll::len(v) < 1)) q.armed = true; if (who < 0 || near_ > far_reach || !q.armed || force < 1.1f) continue;
        doll::Doll& d = puppet[who].d; const doll::V3 mid = d.phase == doll::STANDS ? d.tp[part_] : d.p[part_]; if (doll::dot(v, mid - on) < 0.2f * doll::len(v) * doll::len(mid - on)) continue;      // (on its way out, or along him)
        const float hard = menu::hard_punch(); if (!where) force = std::max(force, fist[h].peak); if (force < hard || ((me.state == 3 || me.state == 4) && (!out_ || press.since >= 0 || now - press.over < 500))) continue; force = std::max(force, hard * 1.6f);      // (only a hard one is the ragdoll's, and drops him; the rest are the game's own punches)
        q.armed = false; q.hit = now; fist[h].armed = false; fist[h].wait_man = -1; const doll::Blow b = d.strike(part_, v, force, hard); static const char* const HOW[] = { "a shove", "a light one", "a strong one, his legs go weak", "he goes down" }; static const int COST[] = { 0, 2, 5, 9 };
        LOGX("a blow, %s %s, %.1f m/s (running %.1f), on man %d's part %d: %s", h ? "right" : "left", where ? "forearm" : "fist", force, play_run, who, part_, HOW[b]); fist_buzz(h, b == doll::SHOVE ? 0.35f : b == doll::LIGHT ? 0.7f : 1.0f, b >= doll::STRONG ? 110 : 60); const bool again = now - puppet[who].downed < 700; if (b == doll::DROP && !again) puppet[who].downed = now; if (!again) doll_cost[who] += COST[b]; if (b != doll::SHOVE && !again) doll_sound[who] = b == doll::LIGHT ? 1 : b == doll::STRONG ? 2 : 3; if (b == doll::DROP) puppet[who].fell = 0;
    }
    play_gold += ((any ? 1.0f : 0.0f) - play_gold) * 0.35f; play_quiet = !any;
    for (int k = 0; k < 6; k++) {
        Puppet& P = puppet[k]; if (!P.ok) continue; doll::Doll& d = P.d; const doll::Phase before = d.phase; const doll::V3 mid = d.phase == doll::STANDS ? d.tp[0] : d.p[0];
        if (d.may_rise()) {
            float x, z; play_spot(k, x, z);
            play_place(k, x, z, game_turn(eye.x - x, eye.z - z));
            LOGX("man %d gets up at %.0f %.0f%s", k, x, z, P.low ? ", outside" : ""); d.rise(); }
        if (d.phase == doll::BRACED && dt > 0) { const doll::V3 l = d.lean(); const float n = doll::len(l); if (n > 0.1f) {      // (pulled from over his feet: they come after)
            if (!P.moved) { P.low = man_at(k).y <= 45; P.yaw = 0; P.at[0] = d.tp[0].x / LIFE; P.at[1] = d.tp[0].z / LIFE; } const float go = std::min(1.6f, (n - 0.1f) * 7) * dt / n / LIFE; float x = P.at[0] + l.x * go, z = P.at[1] + l.z * go;
            if (!P.low) { x = std::clamp(x, -222.0f, 222.0f); z = std::clamp(z, -222.0f, 222.0f); } else { x = std::clamp(x, -430.0f, 430.0f); z = std::clamp(z, -430.0f, 430.0f); if (std::fabs(x) < 310 && std::fabs(z) < 310) { x = P.at[0]; z = P.at[1]; } } play_place(k, x, z); } }
        {   // (what the game's to do with him)
            int want = P.taken || d.phase == doll::STANDS ? 0 : d.phase == doll::LIMP && !d.held() && (P.down || d.still > 0.3f) ? 2 : 1; static float lies[6][2]; const doll::V3 m = d.p[0] * (1 / LIFE);
            if (want == 2 && (!P.down || std::hypot(m.x - lies[k][0], m.z - lies[k][1]) > 25)) { const doll::V3 up = d.p[2] - d.p[0], front = doll::turn(d.q[1], { 0, 0, 1 }); const bool face = front.y < 0; float x, z; play_spot(k, x, z); play_place(k, x, z, (game_turn(up.x, up.z) + LIE_TURN[face]) & 4095); lies[k][0] = m.x; lies[k][1] = m.z; std::lock_guard<std::mutex> l(doll_mtx); doll_order[k].face_down = face; if (!P.down) LOGX("man %d lies there for the game, face %s", k, face ? "down" : "up"); }
            P.down = want == 2; int taken = 0; { std::lock_guard<std::mutex> l(doll_mtx); taken = std::exchange(doll_order[k].taken, 0); if (!taken) doll_order[k].want = want; }
            if (taken) { LOGX("man %d is the game's again, state %d", k, taken); P.taken = true; P.moved = P.down = false; d.settle(); } if (d.phase == doll::STANDS) P.taken = P.moved = false; }
        { static const double toss = 1000 * env_f("NM_XR_PLAY_TOSS", 0); static double at_ = 0; static int last_ = 0; if (!at_) at_ = now; if (toss > 0 && d.phase == doll::STANDS && man_at(k).y > 80 && play_can(k, me) && now - at_ > (k == last_ ? toss * 2 : toss)) { at_ = now; last_ = k; LOGX("a test: man %d is tossed out, from state %d", k, man_at(k).state); d.go_limp(); const float w_ = d.p[0].x > 0 ? 1.0f : -1.0f; for (auto& v : d.v) v = { w_ * (290 * LIFE - std::fabs(d.p[0].x) + 1.6f) * 0.95f, 5.2f, 0 }; } }      // (a test's: over the ropes every so many seconds)
        { static double told = 0; if (tell && ram_w(0x159210u) > 6 && now - told > 3000) { told = now; char t_[200]; int n = 0; for (int j = 0; j < 6; j++) { const u32 w = MEN + MAN * u32(j); n += snprintf(t_ + n, sizeof t_ - size_t(n), " %d:%d/%d%s", j, int(int16_t(ram_h(w + 0xA0))), int(ram_w(0x54B7A0u + 4u * u32(j))), ram_h(w + 0x94) & 1 ? " out" : ""); } LOGX("the Rumble: %d of %d called; each place's man/controller:%s", int(ram_w(0x159214u)), int(ram_w(0x159210u)), t_); } }
        { static const bool mid_ = getenv("NM_XR_PLAY_MID") != nullptr; static double since[6]; if (d.phase != doll::STANDS) since[k] = now; else if (mid_ && k == 1 && now - since[k] > 700 && now - since[k] < 1200) { P.low = false; play_place(k, 0, 0); } }      // (a test's: back to the middle of the ring)
        d.step(dt); if (before == doll::STANDS || before == doll::RISES) P.fell = 0;
        if (d.phase == doll::LIMP && d.age > 0.2f && d.hit > 3.0f) {      // (he lands: each fall costs him once, by its hardest knock; the mat booms)
            const float worth = std::min(14.0f, (d.hit - 3.0f) * 1.7f + 1); if (worth > P.fell + 0.9f) { doll_cost[k] += int(worth) - int(P.fell); P.fell = worth; } if (now - P.landed > 260) { P.landed = now; doll_sound[k] = d.p[0].y > 80 * LIFE && std::fabs(d.p[0].x) < 280 * LIFE && std::fabs(d.p[0].z) < 280 * LIFE ? (d.hit > 5.5f ? 5 : 4) : 6; LOGX("man %d lands at %.1f m/s", k, d.hit); } }
        if (d.held() && d.phase == doll::LIMP && d.p[0].y > d.tp[0].y - 0.15f) P.fell = 0; static double hit_at = 0; if (d.hit > 2.2f && now - hit_at > 160) { hit_at = now; for (int h = 0; h < 2; h++) fist_buzz(h, d.hand[h].holds ? 0.6f : std::min(0.45f, d.hit * 0.06f), 45); }
        if (d.phase != before) LOGX("man %d: %s", k, d.phase == doll::STANDS ? "stands" : d.phase == doll::SETTLES ? "nearly up" : d.phase == doll::RISES ? "rises" : d.phase == doll::BRACED ? "gives" : d.held() ? "limp, held" : "limp");
        if (tell) { float x[3], c[3]; for (int i = 0; i < 2; i++) { const doll::V3 g = (d.phase == doll::STANDS ? d.tp[i ? doll::R_FORE : 1] : d.p[i ? doll::R_FORE : 1]) * (1 / LIFE); float* o = i ? c : x; for (int q = 0; q < 3; q++) o[q] = g.x * pm[q] + g.y * pm[4 + q] + g.z * pm[8 + q] + pm[12 + q]; } fprintf(stderr, "[doll] %.0f man %d phase %d middle %.0f %.0f %.0f | chest in the room %.2f %.2f %.2f forearm %.2f %.2f %.2f\n", now, k, int(d.phase), mid.x / LIFE, mid.y / LIFE, mid.z / LIFE, x[0], x[1], x[2], c[0], c[1], c[2]); }
        if (d.phase != doll::STANDS) play_quiet = false;
        if (d.phase == doll::STANDS && !P.moved) continue;
        float D[doll::PARTS][16]; for (int i = 0; i < doll::PARTS; i++) { float M[16], iv[16]; d.matrix(i, M); if (!inverse4(&wm[size_t(P.ref[i]) * 16], iv)) return; mul4(iv, M, D[i]); }      // (from where the game drew each part to where it is now)
        for (const auto& p : P.parts) if (size_t(p.first) * 16 + 16 <= wm.size()) { float* W = &wm[size_t(p.first) * 16]; const float tint = W[3]; float o[16]; W[3] = 0; mul4(W, D[p.second], o); std::memcpy(W, o, 64); mul4(W, vp, &fm[size_t(p.first) * 16]); W[3] = tint; }
        for (const auto& p : P.shadows) if (size_t(p.first) * 16 + 16 <= wm.size()) { float* W = &wm[size_t(p.first) * 16]; float o[16]; std::memcpy(o, W, 64); const doll::V3 g = d.phase == doll::STANDS ? d.tp[p.second] : d.p[p.second]; o[12] = g.x / LIFE; o[14] = g.z / LIFE; const bool in = std::fabs(o[12]) < 280 && std::fabs(o[14]) < 280 && g.y > 80 * LIFE; o[13] += in == (std::fabs(W[13]) > 45) ? 0.0f : in ? 90.0f : -90.0f; std::memcpy(W, o, 64); mul4(W, vp, &fm[size_t(p.first) * 16]); }
    }
}

static void run() {
    menu::load(arcade::program_folder() / "xr_settings.txt"); place_init();
    if (!start_xr() || !start_vk()) return;
    XrGraphicsBindingVulkan2KHR gb{ XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR, nullptr, inst, phys, dev, qfam, 0 }; XrSessionCreateInfo sc{ XR_TYPE_SESSION_CREATE_INFO, &gb, 0, sysid };
    if (!xr_ok(xrCreateSession(xri, &sc, &ses), "xrCreateSession")) return;
    XrReferenceSpaceCreateInfo rs{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO, nullptr, XR_REFERENCE_SPACE_TYPE_LOCAL, { { 0, 0, 0, 1 }, { 0, 0, 0 } } }; if (!xr_ok(xrCreateReferenceSpace(ses, &rs, &space_local), "the space")) return;
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE; if (XR_FAILED(xrCreateReferenceSpace(ses, &rs, &space_stage))) space_stage = XR_NULL_HANDLE;
    if (perf_ext) if (auto level = xrf<PFN_xrPerfSettingsSetPerformanceLevelEXT>("xrPerfSettingsSetPerformanceLevelEXT")) for (auto d : { XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_DOMAIN_GPU_EXT }) LOGX("speed of the %s: %d", d == XR_PERF_SETTINGS_DOMAIN_CPU_EXT ? "processor" : "graphics", int(level(ses, d, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT)));
    if (!start_objects() || !start_input()) return;
    XrViewConfigurationView vc[2] = { { XR_TYPE_VIEW_CONFIGURATION_VIEW }, { XR_TYPE_VIEW_CONFIGURATION_VIEW } }; uint32_t nv = 2;
    if (!xr_ok(xrEnumerateViewConfigurationViews(xri, sysid, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &nv, vc), "the eyes")) return;
    const float res = env_f("NM_XR_RES", 1.0f);
    if (!make_target(eyes, uint32_t(float(vc[0].recommendedImageRectWidth) * res), uint32_t(float(vc[0].recommendedImageRectHeight) * res), 2) || !make_target(panel, 1280, 960, 1)) return;
    start_menu();
    LOGX("%u x %u an eye, starts at %.0f%%", eyes.w, eyes.h, 100 * sharp * menu::picture_scale()); start_passthrough(); std::atexit(at_exit);
    begin_cb(); { const u32 wh = 0xFFFFFFFFu; white = make_tex(1, 1, &wh, false); const std::vector<u32> z(64 * 32, 0xFF000000u); video_tex = make_tex(64, 32, z.data(), false); } send_cb();
    if (!white || !video_tex) return;
    srvs.assign(HD_MEN * 6, Tex{});
    Frame f, next; bool have = false, next_ok = false; Pace pace; std::vector<float> wm, fm; double log_at = 0, busy = 0; int pics = 0, ups = 0, ups_all = 0;
    if (!make_tron()) LOGX("no picture for the Titantron"); bool tron_due = false, hands_due = false, puppets_due = false;
    Head head; bool placed = false, was_match = false, was_moving = false, view_due = true; float hud_yaw = 0;
    for (;;) {
        { static bool shown = false; shown |= running; away = shown && !running; }
        if (exit_state_ == 1) { vkDeviceWaitIdle(dev); exit_state_ = 2; for (;;) std::this_thread::sleep_for(std::chrono::hours(1)); }
        poll(); if (!running) { tabletop = false; std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
        XrFrameWaitInfo fw{ XR_TYPE_FRAME_WAIT_INFO }; XrFrameState fs{ XR_TYPE_FRAME_STATE };
        if (!xr_ok(xrWaitFrame(ses, &fw, &fs), "xrWaitFrame")) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
        XrFrameBeginInfo fb{ XR_TYPE_FRAME_BEGIN_INFO }; xr_ok(xrBeginFrame(ses, &fb), "xrBeginFrame");
        const double t0 = clock_ms(arcade::platform::ticks()), refresh = fs.predictedDisplayPeriod > 0 ? double(fs.predictedDisplayPeriod) / 1e6 : 13.9, now = t0 + refresh; screen_hz = uint32_t(1000.0 / refresh + 0.5);
        const bool match = arcade_in_match(); tabletop = match || on_stage; Hands hands = read_hands(fs.predictedDisplayTime); const Stage stage = find_stage(fs.predictedDisplayTime);
        const int did = run_menu(hands, head, t0); live_entrances = menu::set.live_entrances != 0;
        if (did & menu::PUT_BACK) { if (!life()) { table_here(head); keep_place(stage); } view_due = true; }
        if (did & menu::VIEW_CHANGED) view_due = true;
        if (match && !was_match && life()) view_due = true;
        if (match && !was_match) lay_slot = -2; if (!match) lay_slot = -1; if (lay_slot == -2 && menu::set.arms) { const Me m = find_me(); if (m.ok && m.state == 1) lay_slot = m.slot; }
        was_match = match;
        {   // (begun with the first man's walk, not his set-up; kept through the set-ups between the men)
            const int es = match || !menu::set.stage3d ? 0 : arcade_entrance_step(); const bool want = es && (on_stage || es % 6 == 0 || es % 6 >= 3);
            if (want && placed && (!on_stage || view_due)) { place_stage(head, stage.ok ? stage.y : -1.5f); hud_yaw = std::atan2(-head.fx, -head.fz); view_due = false; LOGX("the entrance stage, at step %d", es); }
            else if (!want && on_stage) { ring_c[0] = ring_c[1] = ring_c[2] = 0; to_table(); view_due = true; LOGX("the entrance stage is over"); }
            on_stage = want && placed;
        }
        if (view_due && placed) { view_due = false; place_here(head, stage.ok ? stage.y : -1.5f); hud_yaw = std::atan2(-head.fx, -head.fz); }
        { static const bool test = getenv("NM_XR_PLAY") != nullptr; static double up_ = 0; if (!match || find_me().state != 1) up_ = up_ < 0 && match ? up_ : t0; if (test && match && up_ >= 0 && t0 - up_ > 1500) { up_ = -1; menu::set.play = getenv("NM_XR_PLAY_CALM") ? 3 : 2; } static const double most = 1000 * env_f("NM_XR_PLAY", 0); static double on_at = 0; if (menu::set.play < 2) on_at = t0; else if (test && most > 2000 && t0 - on_at > most) menu::set.play = 0;      // (NM_XR_PLAY: on by itself, for that many seconds if more than 2)
        if (!match && menu::set.play == 3) menu::set.play = 1; }
        if (const Me m = find_me(); match && placed && first() && menu::set.play && menu::set.fists && m.ok) { if (!play_on) { play_on = true; LOGX("the ragdoll is on, %d", menu::set.play); } play_men(m); } else if (play_on) play_stop();
        const Hands raw = hands; const bool fists = match && placed && first() && (menu::set.fists || play_on), stopped = menu_up || arcade_match_paused(); hulk_step(raw, head, find_me(), arm.on, stopped, double(fs.predictedDisplayTime) / 1e6);
        const bool power = play_power(), holding = play_on && play_holds(); if (fists) fists_step(hands, head, double(fs.predictedDisplayTime) / 1e6, stopped || holding);
        if (play_on) gold = std::max(gold, play_gold);
        if (power) {      // (the grips hold men, not the arena: the right stick alone turns him. With a man in his hands, nothing that would be a move)
            XrVector2f& r = hands.stick[1]; if (std::fabs(r.x) > std::fabs(r.y)) r.y = 0; else r.x = 0; hands.grip[0] = hands.grip[1] = 0; if (holding) { hands.upper[1] = hands.lower[1] = false; force = {}; } }
        const double hand_now = double(fs.predictedDisplayTime) / 1e6; if (!(match && placed && first())) { ride = 0; ride_on = false; own_ok = false; look_man = -1; }
        else if (!menu_up && !arcade_match_paused()) { const Me m = find_me(); if (!holding && !hulk.shaking) taunt_step(hands, head, m, hand_now); look_step(m, head, t0, grab.man >= 0 && hand_now - grab.over < 700 ? grab.man : -1); }
        const bool moving = match && place_by_hand(hands, head);
        if (was_moving && !moving && !life()) { keep_place(stage); menu::save(); }
        was_moving = moving;
        if (did & menu::CHANGED) menu::save();
        buzz(t0, (did & menu::FELT) != 0);
        fp_hide = fp_headless = false; fp_fade = 0;
        if (match && placed && first()) { const float up_down = hands.stick[1].y; if (power) hands.grip[1] = 1; first_turn(hands, head); if (power) { hands.grip[1] = 0; hands.stick[1] = { 0, menu_up ? 0.0f : up_down }; } first_step(hands, head, stage.ok ? stage.y : -1.5f, t0, arcade_match_paused() || menu_up); probe_first(t0, head); }
        if (match && have) { const XrVector2f was = hands.stick[0]; if (!arcade_match_paused()) turn_stick(hands.stick[0], f.cam[0], head); probe_men(was, hands.stick[0], t0); }
        if (match && first() && !menu_up) force_now(hands, hand_now);
        pad_from(hands, moving);
        begin_cb();
        { std::lock_guard<std::mutex> l(mtx_); if (have_ready_ && !next_ok) { std::swap(next, ready_); have_ready_ = false; next_ok = true; } }
        if (next_ok && pace.due(f, have, next, now)) { std::swap(f, next); next_ok = false; have = true; pace.took(f, refresh, now); take_update(f); ups++; ups_all++; tron_due = hands_due = puppets_due = true; }
        take_video();
        XrViewState vs{ XR_TYPE_VIEW_STATE }; XrView ev[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } }; uint32_t got = 0;
        XrViewLocateInfo vl{ XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, fs.predictedDisplayTime, space_local }; xr_ok(xrLocateViews(ses, &vl, &vs, 2, &got, ev), "the eyes' places");
        const bool seen = (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) && (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT);
        if (seen) {
            head.x = (ev[0].pose.position.x + ev[1].pose.position.x) / 2; head.y = (ev[0].pose.position.y + ev[1].pose.position.y) / 2; head.z = (ev[0].pose.position.z + ev[1].pose.position.z) / 2;
            const XrQuaternionf& q = ev[0].pose.orientation; const float fx = -2 * (q.x * q.z + q.w * q.y), fz = -(1 - 2 * (q.x * q.x + q.y * q.y)), n = std::hypot(fx, fz); if (n > 0.1f) { head.fx = fx / n; head.fz = fz / n; }
            static int tries = 0; if (!placed && (stage.ok || ++tries > 150)) { placed = true; kept_place(stage, head); view_due = true; }      // (the play area can take a moment to be found)
        }
        const bool show = fs.shouldRender && have && !f.draws.empty() && !f.v.empty(), world = show && (match || on_stage) && seen && f.cam[0].valid;
        if (show) {
            const float k = f.snap ? 1.0f : pace.k(f, now); float vp_now[16]; const Cam& c = f.cam[0];
            if (c.moving && k < 1.0f) { float v[16], pr[16]; put_together(c.va, c.vb, k, v); for (int i = 0; i < 16; i++) pr[i] = c.pa[i] + (c.pb[i] - c.pa[i]) * k; mul4(v, pr, vp_now); } else std::memcpy(vp_now, c.vp, 64);
            const size_t nx = std::max<size_t>(f.xf.size(), 1); wm.assign(nx * 16, 0.0f); fm.assign(nx * 16, 0.0f); float ivp[16]; const bool inv = c.valid && inverse4(c.vp, ivp);
            { static const bool dump = getenv("NM_XR_SKEL") != nullptr; static double nx_; if (dump && world && t0 > nx_) {      // (a test: every man's bones, each drawn part's matrix and the box its points fill)
                nx_ = t0 + 250; for (int k_ = 0; k_ < 4; k_++) if (man_at(k_).ok) for (size_t i = 0; i < f.xf.size(); i++) { const Xf& x = f.xf[i]; if (x.target != 0 || x.kind != 1 || (x.key >> 32 & 255) != 1) continue; int bone = -1;
                    for (u32 b = 0; b < 48 && bone < 0; b++) { u32 d = ram_w((b < 28 ? 0x4EBDC0u + 0x1810u * u32(k_) + 0xDCu * b : 0x4B9EE0u + 0x1130u * u32(k_) + 0xDCu * (b - 28)) + 0x14u); for (int g = 0; g < 6 && d >= 0x80000400u && d < 0x80800000u; g++) { if ((d & 0x1FFFFFFFu) == (u32(x.key) & 0x1FFFFFFFu)) { bone = int(b); break; } d = ram_w((d & 0x1FFFFFFFu) + 8); } }
                    if (bone < 0) continue; float M[16], lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f }; int n = 0; put_together(x.b, x.b, 1, M); for (const V& v : f.v) if (v.xf == i) { const float q[3] = { v.x, v.y, v.z }; for (int c = 0; c < 3; c++) { lo[c] = std::min(lo[c], q[c]); hi[c] = std::max(hi[c], q[c]); } n++; }
                    fprintf(stderr, "[skel] %.0f %d %d %d %08X %d", t0, k_, man_at(k_).state, bone, u32(x.key), n); for (int c = 0; c < 3; c++) fprintf(stderr, " %.1f %.1f", lo[c], hi[c]); for (int q = 0; q < 16; q++) fprintf(stderr, " %.4f", M[q]); fputc('\n', stderr); } } }
            find_parts(); const bool hands_on = world && fists && !ride && !small_ring() && !fp_headless && (fp_hide || fp.free); float hand_m[2][16]; bool hand_ok[2]{};
            const bool own_gold = world && fists && !hands_on && !ride && gold > 0.02f;      // (his own hands are the ones to be seen)
            if (hands_on || own_gold) {
                if (hands_due || hand_part.size() != f.xf.size()) { find_hands(f); find_bodies(f, fp_slot); find_arm(f); hands_due = false; }
                float pm[16], ip[16]; place_matrix(pm); if (inverse4(pm, ip)) for (int h = 0; h < 2; h++) if ((hand_ok[h] = hand_shape[h].ok && hands.seen[h])) { float m[16]; hand_in_room(h, fist[h].shown, m); mul4(m, ip, hand_m[h]); hand_m[h][3] = gold > 0.02f ? 13 + std::min(1.0f, gold) : guard_blue > 0.02f && fist[h].red < 0.5f ? 9 + std::min(1.0f, guard_blue) : 7 + std::min(1.0f, std::max(0.0f, fist[h].red)); }
            }
            static const bool bones_on = getenv("NM_XR_BONES") != nullptr; static double bones_next; const bool bones = bones_on && world && t0 > bones_next; if (bones) bones_next = t0 + 1000;
            for (size_t i = 0; i < f.xf.size(); i++) {
                const Xf& x = f.xf[i]; float* W = &wm[i * 16]; if (x.target == 1) { if (x.kind == 1 && f.cam[1].valid) { float o[16]; put_together(x.b, x.b, 1, o); mul4(o, f.cam[1].vp, &fm[i * 16]); } else std::memcpy(&fm[i * 16], x.direct, 64); continue; }
                const int bone = x.key && (fp_hide || bones || hands_on || own_gold || fp_headless || ride) ? my_bone(x.key) : -1;
                if (bones && bone >= 0 && x.kind == 1) { put_together(x.b, x.b, 1, W); fprintf(stderr, "[bone] %d %08X", bone, u32(x.key)); for (int q = 0; q < 16; q++) fprintf(stderr, " %.3f", W[q]); fputc('\n', stderr); }
                if (hands_on && x.target == 0 && bone >= 0 && hand_part[i]) { const int t = hand_part[i] - LEFT_HAND, h = t & 1; if (hand_ok[h]) { if (t < 2) std::memcpy(W, hand_m[h], 64); else { const float at[3] = { hand_shape[h].c[0], hand_shape[h].elbow, hand_shape[h].c[2] }; drawn_together(hand_m[h], at, W); W[3] = hand_m[h][3]; } } continue; }
                if (hands_on && int(i) == arm.xf && arm.rel_ok && hand_ok[arm.hand]) { arm_matrix(hand_m[arm.hand], W); continue; }
                if (x.target != 0 || (fp_hide && bone >= 0) || ((ride || fp_headless) && bone == 5)) continue;      // (left out: all of it at one point)
                if (x.kind == 1) { put_together(x.a, x.b, k, W); mul4(W, vp_now, &fm[i * 16]); if (own_gold && bone >= 0 && (hand_part[i] == LEFT_HAND || hand_part[i] == LEFT_HAND + 1)) W[3] = 13 + std::min(1.0f, gold); }
                else { std::memcpy(&fm[i * 16], x.direct, 64); if (inv && persp_xf(x)) mul4(x.direct, ivp, W); }
            }
            if (play_on && world) { if (puppets_due) { find_puppets(f); puppets_due = false; } play_draw(f, wm, fm, vp_now, raw, head, hand_now, menu_up || arcade_match_paused()); }
            if (hands_on && !stopped && !holding) { fists_touch(wm, double(fs.predictedDisplayTime) / 1e6); arm_touch(wm, double(fs.predictedDisplayTime) / 1e6); } else arm.has = false;
            find_halos(hands_on, hand_ok, t0);
            if (match && placed && first()) ride_step(f, k, head, t0, ups_all);
            if (world && t0 - flash_at < 450 && flash_man >= 0 && !fp_fade) {      // (a short flash on the man just picked out)
                static u32 his[200]; int n = 0; for (u32 b = 0; b < 28; b++) { u32 d = ram_w(0x4EBDC0u + 0x1810u * u32(flash_man) + 0xDCu * b + 0x14u); for (int g = 0; g < 6 && d >= 0x80000400u && d < 0x80800000u && n < 200; g++) { his[n++] = d & 0x1FFFFFFFu; d = ram_w((d & 0x1FFFFFFFu) + 8); } }
                const float much = float(1 - (t0 - flash_at) / 450); for (size_t i = 0; i < f.xf.size(); i++) { const Xf& x = f.xf[i]; if (x.target != 0 || x.kind != 1 || (x.key >> 32 & 255) != 1) continue; for (int q = 0; q < n; q++) if (his[q] == (u32(x.key) & 0x1FFFFFFFu)) { wm[i * 16 + 3] = 11 + much; break; } }
            }
            if (world) { probe(f, wm, t0); find_whole(f, fm); }
            place_box(); sharp_step(world, float(refresh), t0); { const float ps = menu::picture_scale() * sharp; eyes.uw = uint32_t(float(eyes.w) * ps) & ~15u; eyes.uh = uint32_t(float(eyes.h) * ps) & ~15u; } ViewData data{}; float pl[16]; place_matrix(pl);
            if (seen) for (int e = 0; e < 2; e++) { float v[16], p[16], a[16]; eye_view(ev[e].pose, v); eye_proj(ev[e].fov, p); mul4(pl, v, a); mul4(a, p, data.vp[e]); data.eyeclip[e][2] = p[14]; }
            data.edge[0] = half_shown(); data.edge[1] = menu::fade_width(); data.edge[2] = 0; data.edge[3] = fp_fade; if (on_stage) { data.edge[0] = life() ? 6000.0f : STAGE_HALF; data.edge[1] = life() ? 0.0f : 90.0f; data.edge[2] = 0; } for (int i = 0; i < 3; i++) { data.lo[i] = box_lo[i]; data.hi[i] = box_hi[i]; }
            data.lo[3] = place_s;
            const VkBufferUsageFlags SB = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT; bool ch = grow(fr->xf_w, wm.size() * 4, SB); ch |= grow(fr->xf_f, fm.size() * 4, SB); ch |= grow(fr->draws, f.draws.size() * sizeof(DrawCB), SB); ch |= grow(fr->view, sizeof data, SB);
            if (ch) { bind_set(fr->set_w, fr->xf_w, fr->draws, fr->view); bind_set(fr->set_f, fr->xf_f, fr->draws, fr->view); }
            std::memcpy(fr->xf_w.p, wm.data(), wm.size() * 4); std::memcpy(fr->xf_f.p, fm.data(), fm.size() * 4); std::memcpy(fr->view.p, &data, sizeof data);
            for (size_t i = 0; i < f.draws.size(); i++) std::memcpy(fr->draws.p + i * sizeof(DrawCB), &f.draws[i].cb, sizeof(DrawCB));
            if (tron_due && tron.rp && (!world || on_stage || menu::set.cut == 4)) {      // (only where it can be seen, and as often as the game draws it)
                bool any = false; for (const Draw& d : f.draws) if (d.target == 1 && d.count) { any = true; break; }
                static int without = 99; without = any ? 0 : without + 1; if (without > 6) tron_live = false;      // (the game draws it in some updates only: the last is kept a while, as arcade_view_vulkan.cpp does)
                if (any) { begin_pass(tron, 0, false); draw_all(f, TRON, 1, tron); vkCmdEndRenderPass(fr->cb); tron_live = true;
                    barrier(tron_tex->img, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT); }
                tron_due = false;
            }
            begin_pass(panel, acquire(panel), world); draw_all(f, world ? HUD : EVERYTHING, k, panel); vkCmdEndRenderPass(fr->cb);
            if (world) { begin_pass(eyes, acquire(eyes), true); draw_all(f, WORLD, k, eyes); draw_halos(); vkCmdEndRenderPass(fr->cb); }
        }
        const bool menu_sent = copy_menu(); sound_place(world, head);
        send_cb(); if (menu_sent) { XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO }; menu_shown = xr_ok(xrReleaseSwapchainImage(menu_sc, &ri), "the menu's release"); }
        if (show) { release(panel); if (world) release(eyes); }
        busy += clock_ms(arcade::platform::ticks()) - t0; pics++;

        std::vector<const XrCompositionLayerBaseHeader*> layers;
        XrCompositionLayerPassthroughFB lp{ XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, XR_NULL_HANDLE, pass_layer };
        if (pass_layer) layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&lp));
        XrCompositionLayerProjectionView pv[2]; XrCompositionLayerProjection lj{ XR_TYPE_COMPOSITION_LAYER_PROJECTION, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, space_local, 2, pv };
        XrCompositionLayerQuad lq{ XR_TYPE_COMPOSITION_LAYER_QUAD, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, space_local, XR_EYE_VISIBILITY_BOTH, { panel.sc, { { 0, 0 }, { int32_t(panel.w), int32_t(panel.h) } }, 0 }, { { 0, 0, 0, 1 }, { 0, 0, -1.6f } }, { 1.6f, 1.2f } };
        if (world) {
            const float wide = 1370 * place_s * 1.1f; lq.size = { wide, wide * 0.75f }; 
            // (across the ring from the player, and turned to them, wherever they stand)
            float dx = place_p[0] - head.x, dz = place_p[2] - head.z; const float n = std::sqrt(dx * dx + dz * dz); if (n > 0.05f) { dx /= n; dz /= n; } else { dx = 0; dz = -1; }
            const float turn = std::atan2(-dx, -dz); lq.pose.orientation = { 0, std::sin(turn / 2), 0, std::cos(turn / 2) };
            lq.pose.position = { place_p[0] + dx * wide * 0.55f, place_p[1] + wide * 0.62f, place_p[2] + dz * wide * 0.55f };
            if (on_stage && !life()) {      // (the caption: over the stage, its band just above the big screen)
                const float w = 1300 * place_s, o = 400 * place_s; lq.size = { w, w * 0.75f }; lq.pose.position = { place_p[0] + dx * o, place_p[1] + 1060 * place_s + w * 0.24f, place_p[2] + dz * o };
            }
            if (life()) {      // (life-size: a visor in front of the player that comes round after their head)
                float off = std::atan2(-head.fx, -head.fz) - hud_yaw; off = std::atan2(std::sin(off), std::cos(off)); if (std::fabs(off) > 0.35f) hud_yaw += (off - std::copysign(0.35f, off)) * 0.15f;
                lq.pose.orientation = { 0, std::sin(hud_yaw / 2), 0, std::cos(hud_yaw / 2) }; lq.pose.position = { head.x - std::sin(hud_yaw) * 2.4f, head.y + (on_stage ? 1.95f : 0.95f), head.z - std::cos(hud_yaw) * 2.4f }; lq.size = { 2.6f, 1.95f };
            }
            for (uint32_t e = 0; e < 2; e++) pv[e] = { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW, nullptr, ev[e].pose, ev[e].fov, { eyes.sc, { { 0, 0 }, { int32_t(eyes.uw), int32_t(eyes.uh) } }, e } };
        }
        const bool visor = world && (life() || on_stage);
        if (show && !visor) layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&lq));       // (the HUD's panel stands behind the ring)
        if (world) layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&lj));
        if (visor) layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&lq));
        XrCompositionLayerQuad lm{ XR_TYPE_COMPOSITION_LAYER_QUAD, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, space_local, XR_EYE_VISIBILITY_BOTH, { menu_sc, { { 0, 0 }, { menu::W, menu::H } }, 0 }, menu_pose, { 0.92f, 0.69f } };
        if (menu_up && menu_shown) layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&lm));
        XrFrameEndInfo fe{ XR_TYPE_FRAME_END_INFO, nullptr, fs.predictedDisplayTime, blend_mode, fs.shouldRender ? uint32_t(layers.size()) : 0, layers.data() }; xr_ok(xrEndFrame(ses, &fe), "xrEndFrame");
        if (t0 > log_at) {
            if (log_at > 0) LOGX("%.1f pictures/s from %.1f updates/s, %.2f ms of work, graphics %.1f ms, %u wide, %d ways to mix, %zu triangles, %zu draws, %d textures, %s", pics / 5.0, ups / 5.0, busy / std::max(pics, 1), gpu_ms, eyes.uw, fix_ready.load(), f.idx.size() / 3, f.draws.size(), tex_live.load(), world ? "on the table" : "on the panel");
            log_at = t0 + 5000; pics = ups = 0; busy = 0;
        }
    }
}
} // namespace (this file's own)

void backend_run() { run(); LOGX("no picture: the headset's side couldn't start"); for (;;) { { std::lock_guard<std::mutex> l(mtx_); if (have_ready_) { ready_ = Frame{}; have_ready_ = false; } } std::this_thread::sleep_for(std::chrono::milliseconds(5)); } }
void backend_status(char* out, size_t size) { snprintf(out, size, "OpenXR + Vulkan, session state %d, %zu textures", state.load(), srvs.size()); }
} // namespace arcade_view

bool arcade_xr_away() { return arcade_view::away; }
void arcade_xr_pad(ArcadeXrPad& out) { std::lock_guard<std::mutex> l(arcade_view::pad_mtx); out = arcade_view::pad_now; }
bool arcade_xr_tabletop() { return arcade_view::tabletop; }
void arcade_xr_motor(bool on) { arcade_view::motor = on; }
bool arcade_xr_hold_match() { return arcade_view::menu_up; }
bool arcade_xr_live_entrances() { return arcade_view::live_entrances; }
void arcade_xr_walk_in(int slot, int phase, bool lock) {      // (NM_XR_PROBE: a Royal Rumble entrant's steps, for a test of the match going on)
    static const bool on = getenv("NM_XR_PROBE") != nullptr; static int was = -1; if (!on || phase == was) return;
    was = phase; fprintf(stderr, "[xr] walk-in: man %d, phase %d, lock %d, at %u ms\n", slot, phase, int(lock), unsigned(SDL_GetTicks64()));
}
int arcade_xr_touch_hand() { return arcade_view::touch_hand; }
int arcade_xr_grab(int slot) { return slot == arcade_view::look_slot && int32_t(arcade_view::grab_till - SDL_GetTicks()) > 0 ? int(arcade_view::grab_kind) : 0; }
int arcade_xr_strike_hand(int slot) { return arcade_view::strong_hand >= 0 && slot == arcade_view::look_slot && SDL_GetTicks() - arcade_view::strong_at < 1200 ? int(arcade_view::strong_hand) : -1; }
int arcade_xr_target(int slot, int state) {      // (only while he's free to turn to another man)
    const int man = arcade_view::look_man; if (man < 0 || slot != arcade_view::look_slot) return -1; for (int s : { 1, 3, 4, 48, 76, 78, 126, 150 }) if (s == state) return man; return -1;
}
void arcade_xr_cannot_count(int slot, int target, int state, int flags, int area, int control, int rules, int under) { static uint32_t next; if (SDL_GetTicks() < next) return; next = SDL_GetTicks() + 300; fprintf(stderr, "[xr] the referee (slot %d) can't count: after man %d, state %d, flags %04X, area %03X, role %02X, rules %08X, on man %d\n", slot, target, state, unsigned(flags), unsigned(area), unsigned(control), unsigned(rules), under); }
bool arcade_xr_to_count(int slot) { return arcade_view::to_count == slot; }
bool arcade_xr_slap(int slot) { using namespace arcade_view; static uint32_t given; const uint32_t t = SDL_GetTicks(); if (slap_slot != slot || slaps <= 0 || t - given < 120) return false; if (t - slap_at >= 900) { slaps = 0; return false; } slaps--; given = t; return true; }      // (two quick ones while he's on his way down: both count, one after the other)
void arcade_xr_counted(int slot, int count, int phase, bool out, bool ropes) { fprintf(stderr, "[xr] the referee (slot %d)%s: %s %d, %u ms after the slap, phase %d\n", slot, ropes ? ", on the ropes" : "", out ? "a kick-out at" : "counts", count, unsigned(SDL_GetTicks() - arcade_view::slap_at), phase); }
int arcade_xr_touch(int slot) {      // (the game's thread: the man the player's fist has just touched, once)
    using namespace arcade_view; if (touch_slot != slot) return -1; touch_slot = -1; if (SDL_GetTicks() - touch_at > 150) return -1;
    const int man = touch_man; return man >= 0 && man != slot && can_hit(man_at(slot)) && can_be_hit(man) ? man : -1;
}
int arcade_xr_doll_wants(int slot, bool* put, float* x, float* z, bool* low, int* turn, bool* face_down) {      // (the game's thread, at the end of each man's step)
    using namespace arcade_view; std::lock_guard<std::mutex> l(doll_mtx); if (slot < 0 || slot > 5) return 0; auto& o = doll_order[slot]; *put = o.put; *x = o.x; *z = o.z; *low = o.low; *turn = o.turn; *face_down = o.face_down; o.put = false; o.turn = -1; return o.want;
}
void arcade_xr_doll_taken(int slot, int state) { using namespace arcade_view; std::lock_guard<std::mutex> l(doll_mtx); doll_order[slot].want = 0; doll_order[slot].taken = std::max(1, state); }
bool arcade_xr_doll_tied(int state) { return arcade_view::tied(state); }
void arcade_xr_lost(int slot, int state, int target, int now_) { static int said; if (said++ < 20) LOGX("the computer's man %d (state %d) was after man %d, who isn't there: now %d", slot, state, target, now_); }
bool arcade_xr_hulked(int slot) { return arcade_view::hulk.on && slot == arcade_view::look_slot; }      // (the game's thread: he shrugs off blows)
void arcade_xr_shrugged(int slot, int state, int stamina) { LOGX("he shrugs off a blow (slot %d, state %d, stamina %d)", slot, state, stamina); }
int arcade_xr_doll_hurt(int slot, int man, int* sound) {      // (the game's thread: what the ragdoll playground has done to him since the last update)
    using namespace arcade_view; if (!play_on || slot != find_me().slot || man == slot) return 0; static const int S[] = { 0, 0x10E, 0x112, 0x112, 0x11A, 0x11C, 0x10B }; *sound = S[std::clamp(doll_sound[man].exchange(0), 0, 6)]; return doll_cost[man].exchange(0);
}
void arcade_xr_doll_hurt_done(int man, int damage, int stamina) { LOGX("man %d hurt: %d, stamina %d", man, damage, stamina); }
void arcade_xr_touched(int slot, int man, int before, int after) { fprintf(stderr, "[xr] the game's hit: man %d, state %d -> %d, stamina %d\n", man, before, after, int(int16_t(arcade_view::ram_h(arcade_view::MEN + arcade_view::MAN * uint32_t(man) + 0xAA)))); (void)slot; }
bool arcade_xr_lay(int slot) { if (arcade_view::lay_slot != slot) return false; arcade_view::lay_slot = -1; return true; }
int arcade_xr_lay_one(int n, float* at) {      // (three of the ring's corners, a little in; NM_XR_KIND, a test: those kinds, in front of him)
    static const int k = int(arcade_view::env_f("NM_XR_KIND", -1)); static const float X[] = { -150, 150, -150 }, Z[] = { -150, 130, 150 }; at[0] = X[n]; at[1] = 0; at[2] = Z[n]; if (k < 0) return -1; const arcade_view::Me m = arcade_view::find_me(); static const float DX[] = { 0, 75, -75 }, DZ[] = { 60, 0, 0 }; at[0] = -m.x + DX[n]; at[2] = m.z + DZ[n]; return k + n;
}
int arcade_xr_weapon(int slot, float* v) {      // (what the hand does with one, once: 100 + n takes thing n, 2 drops it, 3 throws it)
    using namespace arcade_view; if (slot != arm_slot) return 0; const int w = arm_want.exchange(0); if (!w || SDL_GetTicks() - arm_want_at > 300) return 0; std::memcpy(v, arm_v, 12); return w;
}
int arcade_xr_weapon_hit(int slot, int* hard) {
    using namespace arcade_view; if (slot != arm_slot) return -1; const int m = arm_man.exchange(-1); if (m < 0 || m == slot || SDL_GetTicks() - arm_hit_at > 150) return -1; *hard = arm_hard; return can_hit(man_at(slot)) && can_be_hit(m) ? m : -1;
}
bool arcade_xr_pull(int slot, bool take) {      // (take: he's at such a wall; a hand has just closed there. Not: is it by hand that he's pulling one out)
    using namespace arcade_view; if (slot != arm_slot) return false; const uint32_t t = SDL_GetTicks();
    if (take) { if (!arm_pull_at || t - arm_pull_at > 250) return false; arm_pull_at = 0; arm_pulling_at = t; LOGX("he pulls at the wall"); return true; } return arm_pulling_at && t - arm_pulling_at < 5000;
}
void arcade_xr_weapon_did(int what, int object, int kind, int bits) { static const char* const N[] = { "laid out", "taken up", "dropped", "thrown" }; fprintf(stderr, "[xr] thing %d, kind %d: %s (%X)\n", object, kind, N[what & 3], bits); }
bool arcade_xr_free_weapons() { return arcade_xr_menu::set.arms != 0; }
bool arcade_xr_rumble_again() { return arcade_xr_menu::set.again != 0; }
void arcade_xr_rumble_did(int slot, bool in, int who, int next, int of) { fprintf(stderr, in ? "[xr] the player is the new man, slot %d, who %d (%d of %d called)\n" : "[xr] the player's man is out, slot %d (%d), %d of %d called: he'll be the next one\n", slot, who, next, of); }
void arcade_xr_rumble_flags(int live, int mode, int size, int ring, int every) { if (size) fprintf(stderr, "[xr] a Rumble: live %d, mode %d, %d men, %d at once, every %d s\n", live, mode, size, ring, every); else fprintf(stderr, "[xr] a Rumble the mod had let go of: told again\n"); }
void arcade_xr_hud_empty(int panel, int controller) { static int said; if (said++ < 8) fprintf(stderr, "[xr] the HUD: panel %d's slot is empty (controller %d), drawn as the computer's\n", panel, controller); }

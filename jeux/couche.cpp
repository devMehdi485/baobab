// Baobab, partie jeux : couche Vulkan qui réduit la mémoire vidéo occupée par les textures.
//
// Le jeu demande une texture compressée (BC1 à BC7, ETC2, ASTC) avec tous ses niveaux de détail (« mips »). La couche crée la
// même texture sans les niveaux plus grands que S pixels, puis décale tous les appels qui la visent. Rien n'est recompressé :
// les niveaux gardés sont identiques à l'octet près, on retire seulement le détail le plus fin.
//
// Une seule règle, « un niveau est gardé si son plus grand côté est <= S », et S ne fait que baisser. Une copie d'une ancienne
// texture vers une nouvelle trouve donc toujours sa source ; c'est ainsi que les moteurs font passer les niveaux d'une texture à
// l'autre quand ils chargent à la volée. Seuls les formats compressés sont touchés : leurs niveaux viennent toujours d'un
// chargement, jamais d'un calcul fait à partir du niveau supérieur (Vulkan l'interdit), donc en retirer un ne casse pas les autres.
//
//   BAOBAB_TEXTURES=1       active la couche (une fois installée)
//   BAOBAB_TEXTURE_MAX=N    limite fixe S en pixels ; 0 = mesurer sans rien réduire
//   BAOBAB_VRAM=N           sans limite fixe : budget en Mio (défaut 80 % de la mémoire vidéo), S baisse quand on s'en approche
//   BAOBAB_JOURNAL=fichier  écrit les compteurs, au plus une fois par seconde
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace {

constexpr uint32_t ILLIMITE = 0xFFFFFFFFu;

struct Bloc { uint32_t octets, l, h; };

Bloc bloc(VkFormat f) {
    if (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK) return {8, 4, 4};
    if (f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC4_SNORM_BLOCK) return {8, 4, 4};
    if (f >= VK_FORMAT_BC2_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK) return {16, 4, 4};
    if (f >= VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK && f <= VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK) return {8, 4, 4};
    if (f == VK_FORMAT_EAC_R11_UNORM_BLOCK || f == VK_FORMAT_EAC_R11_SNORM_BLOCK) return {8, 4, 4};
    if (f >= VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK && f <= VK_FORMAT_EAC_R11G11_SNORM_BLOCK) return {16, 4, 4};
    if (f >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK) {
        static const uint8_t d[14][2] = {{4,4},{5,4},{5,5},{6,5},{6,6},{8,5},{8,6},{8,8},{10,5},{10,6},{10,8},{10,10},{12,10},{12,12}};
        const auto & x = d[(f - VK_FORMAT_ASTC_4x4_UNORM_BLOCK)/2];
        return {16, x[0], x[1]};
    }
    return {0, 0, 0};
}

// octets des niveaux [debut, mipLevels[ d'une texture compressée
uint64_t octets(const VkImageCreateInfo & c, uint32_t debut) {
    const Bloc b = bloc(c.format);
    uint64_t s = 0;
    for (uint32_t k = debut; k < c.mipLevels; k++) {
        const uint64_t l = std::max(1u, c.extent.width >> k), h = std::max(1u, c.extent.height >> k);
        s += (l + b.l - 1)/b.l * ((h + b.h - 1)/b.h) * b.octets;
    }
    return s*c.arrayLayers;
}

// textures simples, remplies par des copies et lues par les shaders ; au moindre doute (cube, creuse, partagée...) on n'y touche pas
bool reductible(const VkImageCreateInfo & c) {
    const VkImageUsageFlags usages = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const VkImageCreateFlags drapeaux = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT |
                                        VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT | VK_IMAGE_CREATE_ALIAS_BIT;
    if (c.imageType != VK_IMAGE_TYPE_2D || c.samples != VK_SAMPLE_COUNT_1_BIT || c.tiling != VK_IMAGE_TILING_OPTIMAL ||
        c.mipLevels < 2 || !bloc(c.format).octets || (c.usage & ~usages) || (c.flags & ~drapeaux)) {
        return false;
    }
    for (auto * p = (const VkBaseInStructure *) c.pNext; p; p = p->pNext) {
        if (p->sType != VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) return false;
    }
    return true;
}

// nombre de niveaux à retirer ; 0 si la chaîne ne descend pas jusqu'à S (la règle ne pourrait pas être respectée)
uint32_t niveaux_retires(const VkImageCreateInfo & c, uint32_t S) {
    uint32_t r = 0;
    while (r < c.mipLevels && std::max(c.extent.width >> r, c.extent.height >> r) > S) r++;
    return r < c.mipLevels ? r : 0;
}

#define FONCTIONS(X) \
    X(DestroyDevice) X(AllocateMemory) X(FreeMemory) X(CreateImage) X(DestroyImage) X(CreateImageView) \
    X(GetDeviceImageMemoryRequirements) X(GetDeviceImageMemoryRequirementsKHR) \
    X(CmdCopyImage) X(CmdCopyImage2) X(CmdCopyImage2KHR) X(CmdBlitImage) X(CmdBlitImage2) X(CmdBlitImage2KHR) \
    X(CmdCopyBufferToImage) X(CmdCopyBufferToImage2) X(CmdCopyBufferToImage2KHR) \
    X(CmdCopyImageToBuffer) X(CmdCopyImageToBuffer2) X(CmdCopyImageToBuffer2KHR) \
    X(CmdPipelineBarrier) X(CmdPipelineBarrier2) X(CmdPipelineBarrier2KHR) \
    X(CmdWaitEvents) X(CmdWaitEvents2) X(CmdWaitEvents2KHR) X(CmdSetEvent2) X(CmdSetEvent2KHR)

struct Instance {
    VkInstance h;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkDestroyInstance DestroyInstance;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
    PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties;
};

struct Peripherique {
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
#define X(n) PFN_vk##n n = nullptr;
    FONCTIONS(X)
#undef X
    VkPhysicalDeviceMemoryProperties mem{};

    std::atomic<uint32_t> S{ILLIMITE};
    bool     automatique = false;
    uint64_t budget = 0;

    std::shared_mutex m;
    std::unordered_map<VkImage, uint32_t> retires;        // textures réduites -> niveaux retirés
    struct Compte { uint64_t demande, reel; };
    std::unordered_map<VkImage, Compte> comptes;          // textures compressées
    std::unordered_map<VkDeviceMemory, uint64_t> memoire; // allocations en mémoire vidéo
    std::atomic<uint32_t> n_reduites{0}, incidents{0};
    uint64_t demande = 0, reel = 0, pic_demande = 0, pic_reel = 0, n_textures = 0, n_vues_reduites = 0;
    std::atomic<uint64_t> video{0}, pic_video{0};

    const char * chemin = getenv("BAOBAB_JOURNAL");
    std::mutex m_journal;
    std::chrono::steady_clock::time_point debut = std::chrono::steady_clock::now(), ecrit{};

    // limite courante ; en automatique elle baisse avec le remplissage du budget, sans jamais remonter
    uint32_t limite() {
        if (automatique) {
            const double t = (double) video/budget;
            const uint32_t s = t > 0.95 ? 512 : t > 0.85 ? 1024 : t > 0.65 ? 2048 : ILLIMITE;
            uint32_t a = S.load();
            while (s < a && !S.compare_exchange_weak(a, s)) {}
        }
        return S.load();
    }

    uint32_t reduit(VkImageCreateInfo & c) {
        if (!reductible(c)) return 0;
        const uint32_t r = niveaux_retires(c, limite());
        c.extent.width  = std::max(1u, c.extent.width  >> r);
        c.extent.height = std::max(1u, c.extent.height >> r);
        c.mipLevels -= r;
        return r;
    }

    uint32_t niveaux(VkImage i) {
        if (!n_reduites) return 0;
        std::shared_lock<std::shared_mutex> v(m);
        const auto it = retires.find(i);
        return it == retires.end() ? 0 : it->second;
    }

    void journal(bool force) {
        if (!chemin) return;
        std::lock_guard<std::mutex> v(m_journal);
        const auto t = std::chrono::steady_clock::now();
        if (!force && t - ecrit < std::chrono::seconds(1)) return;
        ecrit = t;
        FILE * f = fopen(chemin, "w");
        if (!f) return;
        std::shared_lock<std::shared_mutex> w(m);
        const double M = 1048576.0;
        fprintf(f, "secondes %.1f\nlimite_px %u\ntextures_compressees %llu\ntextures_reduites %llu\n", std::chrono::duration<double>(t - debut).count(),
                S == ILLIMITE ? 0 : S.load(), (unsigned long long) n_textures, (unsigned long long) n_vues_reduites);
        fprintf(f, "textures_demandees_Mio %.1f\ntextures_reelles_Mio %.1f\npic_textures_demandees_Mio %.1f\npic_textures_reelles_Mio %.1f\n",
                demande/M, reel/M, pic_demande/M, pic_reel/M);
        fprintf(f, "memoire_video_Mio %.1f\npic_memoire_video_Mio %.1f\ncopies_impossibles %u\n", video/M, pic_video/M, incidents.load());
        fclose(f);
    }
};

std::shared_mutex g_m;
std::unordered_map<void *, Instance> g_inst;
std::unordered_map<void *, std::unique_ptr<Peripherique>> g_peri;

void * cle(const void * h) { return *(void * const *) h; }

Peripherique & peri(const void * h) {
    std::shared_lock<std::shared_mutex> v(g_m);
    return *g_peri.at(cle(h));
}

Instance inst(const void * h) {
    std::shared_lock<std::shared_mutex> v(g_m);
    return g_inst.at(cle(h));
}

// décale une plage de niveaux ; faux s'il n'en reste rien
bool decale(VkImageSubresourceRange & p, uint32_t r) {
    if (p.baseMipLevel >= r) { p.baseMipLevel -= r; return true; }
    if (p.levelCount != VK_REMAINING_MIP_LEVELS) {
        const uint32_t fin = p.baseMipLevel + p.levelCount;
        if (fin <= r) return false;
        p.levelCount = fin - r;
    }
    p.baseMipLevel = 0;
    return true;
}

// ---- mémoire et images

VKAPI_ATTR VkResult VKAPI_CALL AllocateMemory(VkDevice h, const VkMemoryAllocateInfo * a, const VkAllocationCallbacks * cb, VkDeviceMemory * out) {
    auto & d = peri(h);
    const VkResult r = d.AllocateMemory(h, a, cb, out);
    if (r == VK_SUCCESS && (d.mem.memoryHeaps[d.mem.memoryTypes[a->memoryTypeIndex].heapIndex].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) {
        const uint64_t v = d.video += a->allocationSize;
        uint64_t p = d.pic_video;
        while (v > p && !d.pic_video.compare_exchange_weak(p, v)) {}
        std::unique_lock<std::shared_mutex> w(d.m);
        d.memoire[*out] = a->allocationSize;
    }
    d.journal(false);
    return r;
}

VKAPI_ATTR void VKAPI_CALL FreeMemory(VkDevice h, VkDeviceMemory m, const VkAllocationCallbacks * cb) {
    auto & d = peri(h);
    {
        std::unique_lock<std::shared_mutex> w(d.m);
        const auto it = d.memoire.find(m);
        if (it != d.memoire.end()) { d.video -= it->second; d.memoire.erase(it); }
    }
    d.FreeMemory(h, m, cb);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice h, const VkImageCreateInfo * ci, const VkAllocationCallbacks * cb, VkImage * out) {
    auto & d = peri(h);
    VkImageCreateInfo c = *ci;
    const uint32_t r = d.reduit(c);
    const VkResult res = d.CreateImage(h, &c, cb, out);
    if (res == VK_SUCCESS && bloc(ci->format).octets) {
        std::unique_lock<std::shared_mutex> w(d.m);
        const Peripherique::Compte n{octets(*ci, 0), octets(*ci, r)};
        if (r) { d.retires[*out] = r; d.n_reduites++; d.n_vues_reduites++; }
        d.comptes[*out] = n;
        d.n_textures++;
        d.demande += n.demande; d.reel += n.reel;
        d.pic_demande = std::max(d.pic_demande, d.demande);
        d.pic_reel    = std::max(d.pic_reel,    d.reel);
    }
    return res;
}

VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice h, VkImage i, const VkAllocationCallbacks * cb) {
    auto & d = peri(h);
    {   // avant l'appel : le pilote peut réattribuer aussitôt la même poignée à une autre image
        std::unique_lock<std::shared_mutex> w(d.m);
        const auto it = d.comptes.find(i);
        if (it != d.comptes.end()) {
            d.demande -= it->second.demande; d.reel -= it->second.reel;
            d.comptes.erase(it);
            if (d.retires.erase(i)) d.n_reduites--;
        }
    }
    d.DestroyImage(h, i, cb);
}

template <class F> void besoins(F bas, VkDevice h, const VkDeviceImageMemoryRequirements * p, VkMemoryRequirements2 * out) {
    VkImageCreateInfo c = *p->pCreateInfo;
    peri(h).reduit(c);
    VkDeviceImageMemoryRequirements q = *p;
    q.pCreateInfo = &c;
    bas(h, &q, out);
}
VKAPI_ATTR void VKAPI_CALL GetDeviceImageMemoryRequirements(VkDevice h, const VkDeviceImageMemoryRequirements * p, VkMemoryRequirements2 * o) { besoins(peri(h).GetDeviceImageMemoryRequirements, h, p, o); }
VKAPI_ATTR void VKAPI_CALL GetDeviceImageMemoryRequirementsKHR(VkDevice h, const VkDeviceImageMemoryRequirements * p, VkMemoryRequirements2 * o) { besoins(peri(h).GetDeviceImageMemoryRequirementsKHR, h, p, o); }

VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice h, const VkImageViewCreateInfo * ci, const VkAllocationCallbacks * cb, VkImageView * out) {
    auto & d = peri(h);
    const uint32_t r = d.niveaux(ci->image);
    if (!r) return d.CreateImageView(h, ci, cb, out);
    VkImageViewCreateInfo c = *ci;
    if (!decale(c.subresourceRange, r)) { // vue sur un niveau retiré : on montre le plus fin de ceux qui restent
        c.subresourceRange.baseMipLevel = 0;
        c.subresourceRange.levelCount   = 1;
    }
    // le niveau minimal d'une vue est compté depuis le niveau 0 de l'image
    VkImageViewMinLodCreateInfoEXT * lod = nullptr;
    for (auto * p = (VkBaseOutStructure *) c.pNext; p; p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_IMAGE_VIEW_MIN_LOD_CREATE_INFO_EXT) lod = (VkImageViewMinLodCreateInfoEXT *) p;
    }
    const float avant = lod ? lod->minLod : 0.0f;
    if (lod) lod->minLod = std::max(0.0f, avant - r);
    const VkResult res = d.CreateImageView(h, &c, cb, out);
    if (lod) lod->minLod = avant;
    return res;
}

// ---- copies : les versions 1 et 2 des structures ont les mêmes noms de champs

template <class R> const R * tampon(Peripherique & d, VkImage i, bool vers_image, uint32_t & n, const R * p, std::vector<R> & v) {
    const uint32_t r = d.niveaux(i);
    if (!r) return p;
    for (uint32_t k = 0; k < n; k++) {
        if (p[k].imageSubresource.mipLevel < r) { if (!vers_image) d.incidents++; continue; }
        v.push_back(p[k]);
        v.back().imageSubresource.mipLevel -= r;
    }
    n = (uint32_t) v.size();
    return v.data();
}

template <class R> const R * entre_images(Peripherique & d, VkImage src, VkImage dst, uint32_t & n, const R * p, std::vector<R> & v) {
    const uint32_t rs = d.niveaux(src), rd = d.niveaux(dst);
    if (!rs && !rd) return p;
    for (uint32_t k = 0; k < n; k++) {
        if (p[k].dstSubresource.mipLevel < rd) continue;
        if (p[k].srcSubresource.mipLevel < rs) { d.incidents++; continue; }
        v.push_back(p[k]);
        v.back().srcSubresource.mipLevel -= rs;
        v.back().dstSubresource.mipLevel -= rd;
    }
    n = (uint32_t) v.size();
    return v.data();
}

// une texture compressée ne peut être que la source d'un blit ; un niveau retiré est remplacé par le plus fin qui reste
template <class R> const R * agrandit(Peripherique & d, VkImage src, uint32_t n, const R * p, std::vector<R> & v) {
    const uint32_t r = d.niveaux(src);
    if (!r) return p;
    v.assign(p, p + n);
    for (auto & x : v) {
        uint32_t & k = x.srcSubresource.mipLevel;
        if (k >= r) { k -= r; continue; }
        for (auto & o : x.srcOffsets) {
            const uint32_t e = r - k;
            o.x = (o.x + (1 << e) - 1) >> e;
            o.y = (o.y + (1 << e) - 1) >> e;
        }
        k = 0;
    }
    return v.data();
}

VKAPI_ATTR void VKAPI_CALL CmdCopyBufferToImage(VkCommandBuffer c, VkBuffer b, VkImage i, VkImageLayout l, uint32_t n, const VkBufferImageCopy * p) {
    auto & d = peri(c); std::vector<VkBufferImageCopy> v;
    p = tampon(d, i, true, n, p, v);
    if (n) d.CmdCopyBufferToImage(c, b, i, l, n, p);
}
VKAPI_ATTR void VKAPI_CALL CmdCopyImageToBuffer(VkCommandBuffer c, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy * p) {
    auto & d = peri(c); std::vector<VkBufferImageCopy> v;
    p = tampon(d, i, false, n, p, v);
    if (n) d.CmdCopyImageToBuffer(c, i, l, b, n, p);
}
VKAPI_ATTR void VKAPI_CALL CmdCopyImage(VkCommandBuffer c, VkImage s, VkImageLayout ls, VkImage t, VkImageLayout lt, uint32_t n, const VkImageCopy * p) {
    auto & d = peri(c); std::vector<VkImageCopy> v;
    p = entre_images(d, s, t, n, p, v);
    if (n) d.CmdCopyImage(c, s, ls, t, lt, n, p);
}
VKAPI_ATTR void VKAPI_CALL CmdBlitImage(VkCommandBuffer c, VkImage s, VkImageLayout ls, VkImage t, VkImageLayout lt, uint32_t n, const VkImageBlit * p, VkFilter f) {
    auto & d = peri(c); std::vector<VkImageBlit> v;
    d.CmdBlitImage(c, s, ls, t, lt, n, agrandit(d, s, n, p, v), f);
}

template <class F> void vers_image2(F bas, VkCommandBuffer c, const VkCopyBufferToImageInfo2 * p) {
    std::vector<VkBufferImageCopy2> v; VkCopyBufferToImageInfo2 q = *p;
    q.pRegions = tampon(peri(c), p->dstImage, true, q.regionCount, p->pRegions, v);
    if (q.regionCount) bas(c, &q);
}
template <class F> void vers_tampon2(F bas, VkCommandBuffer c, const VkCopyImageToBufferInfo2 * p) {
    std::vector<VkBufferImageCopy2> v; VkCopyImageToBufferInfo2 q = *p;
    q.pRegions = tampon(peri(c), p->srcImage, false, q.regionCount, p->pRegions, v);
    if (q.regionCount) bas(c, &q);
}
template <class F> void images2(F bas, VkCommandBuffer c, const VkCopyImageInfo2 * p) {
    std::vector<VkImageCopy2> v; VkCopyImageInfo2 q = *p;
    q.pRegions = entre_images(peri(c), p->srcImage, p->dstImage, q.regionCount, p->pRegions, v);
    if (q.regionCount) bas(c, &q);
}
template <class F> void blit2(F bas, VkCommandBuffer c, const VkBlitImageInfo2 * p) {
    std::vector<VkImageBlit2> v; VkBlitImageInfo2 q = *p;
    q.pRegions = agrandit(peri(c), p->srcImage, q.regionCount, p->pRegions, v);
    bas(c, &q);
}
#define DEUX(nom, info, fct) \
    VKAPI_ATTR void VKAPI_CALL nom(VkCommandBuffer c, const info * p) { fct(peri(c).nom, c, p); } \
    VKAPI_ATTR void VKAPI_CALL nom##KHR(VkCommandBuffer c, const info * p) { fct(peri(c).nom##KHR, c, p); }
DEUX(CmdCopyBufferToImage2, VkCopyBufferToImageInfo2, vers_image2)
DEUX(CmdCopyImageToBuffer2, VkCopyImageToBufferInfo2, vers_tampon2)
DEUX(CmdCopyImage2, VkCopyImageInfo2, images2)
DEUX(CmdBlitImage2, VkBlitImageInfo2, blit2)

// ---- barrières

template <class B> const B * barrieres(Peripherique & d, uint32_t & n, const B * p, std::vector<B> & v) {
    if (!d.n_reduites || !std::any_of(p, p + n, [&](const B & b) { return d.niveaux(b.image) != 0; })) return p;
    for (uint32_t k = 0; k < n; k++) {
        B b = p[k];
        const uint32_t r = d.niveaux(b.image);
        if (!r || decale(b.subresourceRange, r)) v.push_back(b);
    }
    n = (uint32_t) v.size();
    return v.data();
}

VKAPI_ATTR void VKAPI_CALL CmdPipelineBarrier(VkCommandBuffer c, VkPipelineStageFlags s, VkPipelineStageFlags t, VkDependencyFlags f, uint32_t nm, const VkMemoryBarrier * m,
        uint32_t nb, const VkBufferMemoryBarrier * b, uint32_t n, const VkImageMemoryBarrier * p) {
    auto & d = peri(c); std::vector<VkImageMemoryBarrier> v;
    p = barrieres(d, n, p, v);
    d.CmdPipelineBarrier(c, s, t, f, nm, m, nb, b, n, p);
}
VKAPI_ATTR void VKAPI_CALL CmdWaitEvents(VkCommandBuffer c, uint32_t ne, const VkEvent * e, VkPipelineStageFlags s, VkPipelineStageFlags t, uint32_t nm, const VkMemoryBarrier * m,
        uint32_t nb, const VkBufferMemoryBarrier * b, uint32_t n, const VkImageMemoryBarrier * p) {
    auto & d = peri(c); std::vector<VkImageMemoryBarrier> v;
    p = barrieres(d, n, p, v);
    d.CmdWaitEvents(c, ne, e, s, t, nm, m, nb, b, n, p);
}

VkDependencyInfo dependance(Peripherique & d, const VkDependencyInfo & p, std::vector<VkImageMemoryBarrier2> & v) {
    VkDependencyInfo q = p;
    q.pImageMemoryBarriers = barrieres(d, q.imageMemoryBarrierCount, p.pImageMemoryBarriers, v);
    return q;
}
template <class F> void barriere2(F bas, VkCommandBuffer c, const VkDependencyInfo * p) {
    std::vector<VkImageMemoryBarrier2> v;
    const VkDependencyInfo q = dependance(peri(c), *p, v);
    bas(c, &q);
}
DEUX(CmdPipelineBarrier2, VkDependencyInfo, barriere2)

template <class F> void signale2(F bas, VkCommandBuffer c, VkEvent e, const VkDependencyInfo * p) {
    std::vector<VkImageMemoryBarrier2> v;
    const VkDependencyInfo q = dependance(peri(c), *p, v);
    bas(c, e, &q);
}
VKAPI_ATTR void VKAPI_CALL CmdSetEvent2(VkCommandBuffer c, VkEvent e, const VkDependencyInfo * p) { signale2(peri(c).CmdSetEvent2, c, e, p); }
VKAPI_ATTR void VKAPI_CALL CmdSetEvent2KHR(VkCommandBuffer c, VkEvent e, const VkDependencyInfo * p) { signale2(peri(c).CmdSetEvent2KHR, c, e, p); }

template <class F> void attend2(F bas, VkCommandBuffer c, uint32_t n, const VkEvent * e, const VkDependencyInfo * p) {
    auto & d = peri(c);
    std::vector<std::vector<VkImageMemoryBarrier2>> v(n);
    std::vector<VkDependencyInfo> q(n);
    for (uint32_t k = 0; k < n; k++) q[k] = dependance(d, p[k], v[k]);
    bas(c, n, e, q.data());
}
VKAPI_ATTR void VKAPI_CALL CmdWaitEvents2(VkCommandBuffer c, uint32_t n, const VkEvent * e, const VkDependencyInfo * p) { attend2(peri(c).CmdWaitEvents2, c, n, e, p); }
VKAPI_ATTR void VKAPI_CALL CmdWaitEvents2KHR(VkCommandBuffer c, uint32_t n, const VkEvent * e, const VkDependencyInfo * p) { attend2(peri(c).CmdWaitEvents2KHR, c, n, e, p); }

// ---- création et destruction

// Ces extensions désignent des niveaux d'image par des fonctions que la couche ne traduit pas (liste vérifiée dans le registre
// Vulkan 1.4.372). On les cache au jeu ; s'il en active une quand même, la couche mesure sans rien réduire.
const char * const NON_TRADUITES[] = {
    "VK_EXT_descriptor_heap", "VK_KHR_copy_memory_indirect", "VK_NV_copy_memory_indirect", "VK_KHR_device_address_commands",
};
bool non_traduite(const char * n) {
    return std::any_of(std::begin(NON_TRADUITES), std::end(NON_TRADUITES), [&](const char * x) { return !strcmp(x, n); });
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice h, const VkAllocationCallbacks * cb) {
    if (!h) return;
    auto & d = peri(h);
    d.journal(true);
    const auto bas = d.DestroyDevice;
    void * k = cle(h);
    bas(h, cb);
    std::unique_lock<std::shared_mutex> v(g_m);
    g_peri.erase(k);
}

template <class I> I * maillon(const void * p, VkStructureType t) {
    auto * q = (I *) p;
    while (q && !(q->sType == t && q->function == VK_LAYER_LINK_INFO)) q = (I *) q->pNext;
    return q;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo * ci, const VkAllocationCallbacks * cb, VkInstance * out) {
    auto * l = maillon<VkLayerInstanceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!l) return VK_ERROR_INITIALIZATION_FAILED;
    const auto gipa = l->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    l->u.pLayerInfo = l->u.pLayerInfo->pNext;
    const VkResult r = ((PFN_vkCreateInstance) gipa(VK_NULL_HANDLE, "vkCreateInstance"))(ci, cb, out);
    if (r != VK_SUCCESS) return r;
#define I(n) (PFN_vk##n) gipa(*out, "vk" #n)
    const Instance i{*out, gipa, I(DestroyInstance), I(GetPhysicalDeviceMemoryProperties), I(EnumerateDeviceExtensionProperties)};
#undef I
    std::unique_lock<std::shared_mutex> v(g_m);
    g_inst[cle(*out)] = i;
    return r;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance h, const VkAllocationCallbacks * cb) {
    if (!h) return;
    const Instance i = inst(h);
    void * k = cle(h);
    i.DestroyInstance(h, cb);
    std::unique_lock<std::shared_mutex> v(g_m);
    g_inst.erase(k);
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char * couche, uint32_t * n, VkExtensionProperties * out) {
    const Instance i = inst(p);
    const char * max = getenv("BAOBAB_TEXTURE_MAX");
    if (couche || (max && !atoi(max))) return i.EnumerateDeviceExtensionProperties(p, couche, n, out);
    uint32_t t = 0;
    VkResult r = i.EnumerateDeviceExtensionProperties(p, nullptr, &t, nullptr);
    if (r != VK_SUCCESS) return r;
    std::vector<VkExtensionProperties> v(t);
    r = i.EnumerateDeviceExtensionProperties(p, nullptr, &t, v.data());
    if (r != VK_SUCCESS) return r;
    v.resize(t);
    v.erase(std::remove_if(v.begin(), v.end(), [](const VkExtensionProperties & e) { return non_traduite(e.extensionName); }), v.end());
    if (!out) { *n = (uint32_t) v.size(); return VK_SUCCESS; }
    const uint32_t k = std::min<uint32_t>(*n, (uint32_t) v.size());
    std::copy_n(v.begin(), k, out);
    *n = k;
    return k < v.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo * ci, const VkAllocationCallbacks * cb, VkDevice * out) {
    auto * l = maillon<VkLayerDeviceCreateInfo>(ci->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (!l) return VK_ERROR_INITIALIZATION_FAILED;
    const Instance i = inst(p);
    const auto gipa = l->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const auto gdpa = l->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    l->u.pLayerInfo = l->u.pLayerInfo->pNext;
    const VkResult r = ((PFN_vkCreateDevice) gipa(i.h, "vkCreateDevice"))(p, ci, cb, out);
    if (r != VK_SUCCESS) return r;

    auto d = std::make_unique<Peripherique>();
    d->gdpa = gdpa;
#define X(n) d->n = (PFN_vk##n) gdpa(*out, "vk" #n);
    FONCTIONS(X)
#undef X
    i.GetPhysicalDeviceMemoryProperties(p, &d->mem);
    uint64_t video = 0;
    for (uint32_t k = 0; k < d->mem.memoryHeapCount; k++) {
        if (d->mem.memoryHeaps[k].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) video = std::max<uint64_t>(video, d->mem.memoryHeaps[k].size);
    }
    const char * max = getenv("BAOBAB_TEXTURE_MAX"), * vram = getenv("BAOBAB_VRAM");
    const bool inconnue = std::any_of(ci->ppEnabledExtensionNames, ci->ppEnabledExtensionNames + ci->enabledExtensionCount, non_traduite);
    if (inconnue) {
        fprintf(stderr, "baobab : ce jeu utilise une extension Vulkan que la couche ne sait pas traduire ; textures laissées intactes\n");
    } else if (max) {
        if (atoi(max) > 0) d->S = (uint32_t) atoi(max);
    } else {
        d->budget = vram && atoll(vram) > 0 ? (uint64_t) atoll(vram) << 20 : video/10*8;
        d->automatique = d->budget > 0;
    }
    std::unique_lock<std::shared_mutex> v(g_m);
    g_peri[cle(*out)] = std::move(d);
    return r;
}

PFN_vkVoidFunction fonction_peripherique(const char * n) {
    if (strncmp(n, "vk", 2)) return nullptr;
#define X(f) if (!strcmp(n + 2, #f)) return (PFN_vkVoidFunction) f;
    FONCTIONS(X)
#undef X
    return nullptr;
}

// Ces deux fonctions restent internes : exportées sous leur vrai nom, elles seraient confondues avec celles du chargeur Vulkan.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice h, const char * n) {
    if (!strcmp(n, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction) GetDeviceProcAddr;
    const auto bas = peri(h).gdpa(h, n);
    const auto f = bas ? fonction_peripherique(n) : nullptr; // une fonction absente du pilote reste absente
    return f ? f : bas;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance h, const char * n) {
#define X(f) if (!strcmp(n, "vk" #f)) return (PFN_vkVoidFunction) f;
    X(CreateInstance) X(DestroyInstance) X(CreateDevice) X(EnumerateDeviceExtensionProperties) X(GetInstanceProcAddr) X(GetDeviceProcAddr)
#undef X
    if (!h) return nullptr;
    const auto bas = inst(h).gipa(h, n);
    const auto f = bas ? fonction_peripherique(n) : nullptr;
    return f ? f : bas;
}

} // namespace

extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface * v) {
    if (v->loaderLayerInterfaceVersion < 2) return VK_ERROR_INITIALIZATION_FAILED;
    v->loaderLayerInterfaceVersion  = 2;
    v->pfnGetInstanceProcAddr       = GetInstanceProcAddr;
    v->pfnGetDeviceProcAddr         = GetDeviceProcAddr;
    v->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}

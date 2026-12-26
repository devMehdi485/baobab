// Essai de la couche sans jeu : charge des textures BC1 avec tous leurs niveaux, en fait passer une par une copie image à image
// (comme le streaming d'un moteur), dessine un sol en perspective et relit chaque niveau à l'écran. Sort une image PPM.
// Le même programme tourne avec et sans la couche ; essai.sh compare les deux images et les compteurs.
#include <vulkan/vulkan.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "essai.vert.h"
#include "essai.frag.h"

#define V(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s:%d %s -> %d\n", __FILE__, __LINE__, #x, r_); exit(1); } } while (0)

static VkPhysicalDevice gpu; static VkDevice dev; static VkQueue file; static VkCommandPool pool;

static uint32_t type_memoire(uint32_t bits, VkMemoryPropertyFlags f) {
    VkPhysicalDeviceMemoryProperties p; vkGetPhysicalDeviceMemoryProperties(gpu, &p);
    for (uint32_t i = 0; i < p.memoryTypeCount; i++) if ((bits >> i & 1) && (p.memoryTypes[i].propertyFlags & f) == f) return i;
    exit(1);
}
struct Tampon { VkBuffer b; VkDeviceMemory m; uint8_t * p; };
static Tampon tampon(VkDeviceSize n, VkBufferUsageFlags u) {
    Tampon t; VkBufferCreateInfo c{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; c.size = n; c.usage = u; V(vkCreateBuffer(dev, &c, 0, &t.b));
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, t.b, &r);
    VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; a.allocationSize = r.size;
    a.memoryTypeIndex = type_memoire(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    V(vkAllocateMemory(dev, &a, 0, &t.m)); V(vkBindBufferMemory(dev, t.b, t.m, 0)); V(vkMapMemory(dev, t.m, 0, n, 0, (void **) &t.p)); return t;
}
struct Image { VkImage i; VkDeviceMemory m; VkDeviceSize taille; };
static Image image(uint32_t l, uint32_t h, uint32_t niv, VkFormat f, VkImageUsageFlags u) {
    Image t; VkImageCreateInfo c{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; c.imageType = VK_IMAGE_TYPE_2D; c.format = f; c.extent = {l, h, 1}; c.mipLevels = niv; c.arrayLayers = 1;
    c.samples = VK_SAMPLE_COUNT_1_BIT; c.usage = u; V(vkCreateImage(dev, &c, 0, &t.i));
    VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, t.i, &r); t.taille = r.size;
    // la même question posée sans l'image doit donner une réponse compatible
    VkDeviceImageMemoryRequirements q{VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS}; q.pCreateInfo = &c; VkMemoryRequirements2 r2{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceImageMemoryRequirements(dev, &q, &r2); if (r2.memoryRequirements.size < r.size) { fprintf(stderr, "besoins incoherents\n"); exit(1); }
    VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; a.allocationSize = r.size; a.memoryTypeIndex = type_memoire(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    V(vkAllocateMemory(dev, &a, 0, &t.m)); V(vkBindImageMemory(dev, t.i, t.m, 0)); return t;
}
static VkImageView vue(VkImage i, VkFormat f, uint32_t base, uint32_t n) {
    VkImageViewCreateInfo c{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; c.image = i; c.viewType = VK_IMAGE_VIEW_TYPE_2D; c.format = f; c.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base, n, 0, 1};
    VkImageView v; V(vkCreateImageView(dev, &c, 0, &v)); return v;
}
static VkCommandBuffer debut() {
    VkCommandBufferAllocateInfo a{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; a.commandPool = pool; a.commandBufferCount = 1; VkCommandBuffer c; V(vkAllocateCommandBuffers(dev, &a, &c));
    VkCommandBufferBeginInfo b{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; V(vkBeginCommandBuffer(c, &b)); return c;
}
static void fin(VkCommandBuffer c) {
    V(vkEndCommandBuffer(c)); VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO}; s.commandBufferCount = 1; s.pCommandBuffers = &c; V(vkQueueSubmit(file, 1, &s, 0)); V(vkQueueWaitIdle(file));
}
static void barriere(VkCommandBuffer c, VkImage i, uint32_t base, uint32_t n, VkImageLayout a, VkImageLayout b) {
    VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; m.srcAccessMask = m.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; m.oldLayout = a; m.newLayout = b;
    m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; m.image = i; m.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base, n, 0, 1};
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &m);
}
static void barriere2(VkCommandBuffer c, VkImage i, uint32_t base, uint32_t n, VkImageLayout a, VkImageLayout b) {
    VkImageMemoryBarrier2 m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2}; m.srcStageMask = m.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; m.srcAccessMask = m.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    m.oldLayout = a; m.newLayout = b; m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; m.image = i; m.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base, n, 0, 1};
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; d.imageMemoryBarrierCount = 1; d.pImageMemoryBarriers = &m; vkCmdPipelineBarrier2(c, &d);
}

// motif : briques avec du grain, moyenné par zone pour chaque niveau ; codé en BC1 par les extrêmes de luminance
static std::vector<uint8_t> motif(uint32_t t) {
    std::vector<uint8_t> v(t*t*3); uint32_t g = 7;
    for (uint32_t y = 0; y < t; y++) for (uint32_t x = 0; x < t; x++) {
        const float u = 16.f*x/t + (((int) (32.f*y/t)) & 1)*.5f, w = 32.f*y/t; const bool joint = u - floorf(u) < .06f || w - floorf(w) < .12f;
        g = g*1664525u + 1013904223u; const int b = (g >> 24)/6; const float o = .8f + .2f*sinf(37.f*floorf(u) + 91.f*floorf(w));
        const float c[3] = {170*o, 74*o, 52*o};
        for (int k = 0; k < 3; k++) v[(y*t + x)*3 + k] = (uint8_t) std::fmin(255.f, (joint ? 150 : c[k]) + b);
    }
    return v;
}
static std::vector<uint8_t> moitie(const std::vector<uint8_t> & s, uint32_t t) {
    const uint32_t m = t/2; std::vector<uint8_t> d(m*m*3);
    for (uint32_t y = 0; y < m; y++) for (uint32_t x = 0; x < m; x++) for (int k = 0; k < 3; k++)
        d[(y*m + x)*3 + k] = (s[(2*y*t + 2*x)*3 + k] + s[(2*y*t + 2*x + 1)*3 + k] + s[((2*y + 1)*t + 2*x)*3 + k] + s[((2*y + 1)*t + 2*x + 1)*3 + k] + 2)/4;
    return d;
}
static void bc1(const std::vector<uint8_t> & s, uint32_t t, uint8_t * out) {
    for (uint32_t by = 0; by < (t + 3)/4; by++) for (uint32_t bx = 0; bx < (t + 3)/4; bx++, out += 8) {
        int lo = 1 << 30, hi = -1, il = 0, ih = 0, lum[16]; const uint8_t * px[16];
        for (int i = 0; i < 16; i++) {
            const uint32_t x = std::fmin(t - 1, bx*4 + i%4), y = std::fmin(t - 1, by*4 + i/4); px[i] = &s[(y*t + x)*3]; lum[i] = 2*px[i][0] + 4*px[i][1] + px[i][2];
            if (lum[i] < lo) { lo = lum[i]; il = i; } if (lum[i] > hi) { hi = lum[i]; ih = i; }
        }
        auto c565 = [](const uint8_t * p) { return (uint16_t) ((p[0] >> 3) << 11 | (p[1] >> 2) << 5 | p[2] >> 3); };
        uint16_t a = c565(px[ih]), b = c565(px[il]); if (a < b) { const uint16_t z = a; a = b; b = z; }
        uint32_t idx = 0;
        if (a != b) for (int i = 0; i < 16; i++) { const int q = hi == lo ? 0 : (3*(hi - lum[i]) + (hi - lo)/2)/(hi - lo); const uint32_t code[4] = {0, 2, 3, 1}; idx |= code[q] << (2*i); }
        memcpy(out, &a, 2); memcpy(out + 2, &b, 2); memcpy(out + 4, &idx, 4);
    }
}

int main(int argc, char ** argv) {
    const char * sortie = argc > 1 ? argv[1] : "essai.ppm";
    const uint32_t T = argc > 2 ? atoi(argv[2]) : 2048, L = 1280, H = 720; uint32_t N = 1; while (T >> N) N++;
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO}; ai.apiVersion = VK_API_VERSION_1_3; VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ic.pApplicationInfo = &ai;
    VkInstance inst; V(vkCreateInstance(&ic, 0, &inst)); uint32_t n = 1; vkEnumeratePhysicalDevices(inst, &n, &gpu); if (!n) return 1;
    float pr = 1; VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qc.queueCount = 1; qc.pQueuePriorities = &pr;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES}; f13.synchronization2 = f13.dynamicRendering = f13.maintenance4 = VK_TRUE;
    VkPhysicalDeviceFeatures f{}; f.textureCompressionBC = VK_TRUE;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dc.pNext = &f13; dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &qc; dc.pEnabledFeatures = &f; V(vkCreateDevice(gpu, &dc, 0, &dev));
    vkGetDeviceQueue(dev, 0, 0, &file); VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; V(vkCreateCommandPool(dev, &pc, 0, &pool));

    // chaîne complète en BC1 dans un tampon
    const VkFormat BC = VK_FORMAT_BC1_RGB_SRGB_BLOCK; std::vector<VkBufferImageCopy> reg(N); VkDeviceSize pos = 0;
    for (uint32_t k = 0; k < N; k++) { const uint32_t t = T >> k; reg[k] = {}; reg[k].bufferOffset = pos; reg[k].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, k, 0, 1}; reg[k].imageExtent = {t, t, 1}; pos += (t + 3)/4*((t + 3)/4)*8; }
    Tampon tp = tampon(pos, VK_BUFFER_USAGE_TRANSFER_SRC_BIT); auto px = motif(T); for (uint32_t k = 0; k < N; k++) { bc1(px, T >> k, tp.p + reg[k].bufferOffset); if (k + 1 < N) px = moitie(px, T >> k); }

    // A : niveaux 1..N-1 d'abord (texture deux fois plus petite), puis B, la texture complète, reçoit ces niveaux par copie et le niveau 0 par chargement
    const VkImageUsageFlags U = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    Image a = image(T/2, T/2, N - 1, BC, U), b = image(T, T, N, BC, U);
    VkCommandBuffer c = debut(); barriere(c, a.i, 0, VK_REMAINING_MIP_LEVELS, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    auto ra = std::vector<VkBufferImageCopy>(reg.begin() + 1, reg.end()); for (auto & r : ra) r.imageSubresource.mipLevel--; vkCmdCopyBufferToImage(c, tp.b, a.i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, N - 1, ra.data());
    barriere(c, a.i, 0, N - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    for (uint32_t k = 0; k < N; k++) barriere2(c, b.i, k, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); // un niveau à la fois
    std::vector<VkImageCopy2> ci(N - 1, {VK_STRUCTURE_TYPE_IMAGE_COPY_2}); for (uint32_t k = 0; k + 1 < N; k++) { ci[k].srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, k, 0, 1}; ci[k].dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, k + 1, 0, 1}; ci[k].extent = {T >> (k + 1), T >> (k + 1), 1}; }
    VkCopyImageInfo2 cii{VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2}; cii.srcImage = a.i; cii.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; cii.dstImage = b.i; cii.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; cii.regionCount = N - 1; cii.pRegions = ci.data(); vkCmdCopyImage2(c, &cii);
    VkBufferImageCopy2 r0{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2}; r0.imageSubresource = reg[0].imageSubresource; r0.imageExtent = reg[0].imageExtent; VkCopyBufferToImageInfo2 bi{VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2}; bi.srcBuffer = tp.b; bi.dstImage = b.i; bi.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; bi.regionCount = 1; bi.pRegions = &r0; vkCmdCopyBufferToImage2(c, &bi);
    barriere(c, b.i, 0, 2, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); barriere(c, b.i, 2, VK_REMAINING_MIP_LEVELS, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    fin(c);

    // rendu : à gauche et au centre un sol en perspective, à droite une vue séparée du niveau 0 (qui peut avoir été retiré)
    Image cible = image(L, H, 1, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT); VkImageView vc = vue(cible.i, VK_FORMAT_R8G8B8A8_SRGB, 0, 1), v[2] = {vue(b.i, BC, 0, VK_REMAINING_MIP_LEVELS), vue(b.i, BC, 0, 1)};
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; sc.magFilter = sc.minFilter = VK_FILTER_LINEAR; sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR; sc.maxLod = VK_LOD_CLAMP_NONE; VkSampler ech; V(vkCreateSampler(dev, &sc, 0, &ech));
    VkDescriptorSetLayoutBinding lb[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0}, {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0}};
    VkDescriptorSetLayoutCreateInfo lc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; lc.bindingCount = 2; lc.pBindings = lb; VkDescriptorSetLayout dl; V(vkCreateDescriptorSetLayout(dev, &lc, 0, &dl));
    VkPipelineLayoutCreateInfo plc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; plc.setLayoutCount = 1; plc.pSetLayouts = &dl; VkPipelineLayout pl; V(vkCreatePipelineLayout(dev, &plc, 0, &pl));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}; VkDescriptorPoolCreateInfo dpc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dpc.maxSets = 1; dpc.poolSizeCount = 1; dpc.pPoolSizes = &ps; VkDescriptorPool dp; V(vkCreateDescriptorPool(dev, &dpc, 0, &dp));
    VkDescriptorSetAllocateInfo dsa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; dsa.descriptorPool = dp; dsa.descriptorSetCount = 1; dsa.pSetLayouts = &dl; VkDescriptorSet ds; V(vkAllocateDescriptorSets(dev, &dsa, &ds));
    VkDescriptorImageInfo di[2]; VkWriteDescriptorSet w[2]; for (int i = 0; i < 2; i++) { di[i] = {ech, v[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w[i].dstSet = ds; w[i].dstBinding = i; w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &di[i]; } vkUpdateDescriptorSets(dev, 2, w, 0, 0);
    auto module = [&](const uint32_t * p, size_t t) { VkShaderModuleCreateInfo m{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; m.codeSize = t; m.pCode = p; VkShaderModule s; V(vkCreateShaderModule(dev, &m, 0, &s)); return s; };
    VkPipelineShaderStageCreateInfo et[2]; et[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}; et[0].stage = VK_SHADER_STAGE_VERTEX_BIT; et[0].module = module(essai_vert, sizeof essai_vert); et[0].pName = "main"; et[1] = et[0]; et[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; et[1].module = module(essai_frag, sizeof essai_frag);
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO}; VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport vp{0, 0, (float) L, (float) H, 0, 1}; VkRect2D sr{{0, 0}, {L, H}}; VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vs.viewportCount = vs.scissorCount = 1; vs.pViewports = &vp; vs.pScissors = &sr;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; rs.lineWidth = 1; VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba{}; ba.colorWriteMask = 15; VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &ba;
    const VkFormat FC = VK_FORMAT_R8G8B8A8_SRGB; VkPipelineRenderingCreateInfo prc{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; prc.colorAttachmentCount = 1; prc.pColorAttachmentFormats = &FC;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; gp.pNext = &prc; gp.stageCount = 2; gp.pStages = et; gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vs; gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pColorBlendState = &cb; gp.layout = pl;
    VkPipeline pipe; V(vkCreateGraphicsPipelines(dev, 0, 1, &gp, 0, &pipe));
    Tampon lu = tampon(L*H*4, VK_BUFFER_USAGE_TRANSFER_DST_BIT); c = debut(); barriere(c, cible.i, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo at{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; at.imageView = vc; at.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; at.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO}; ri.renderArea = sr; ri.layerCount = 1; ri.colorAttachmentCount = 1; ri.pColorAttachments = &at; vkCmdBeginRendering(c, &ri); vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, 0); vkCmdDraw(c, 3, 1, 0, 0); vkCmdEndRendering(c);
    barriere(c, cible.i, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); VkBufferImageCopy rl{}; rl.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rl.imageExtent = {L, H, 1}; vkCmdCopyImageToBuffer(c, cible.i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, lu.b, 1, &rl); fin(c);
    FILE * o = fopen(sortie, "wb"); if (!o) return 1; fprintf(o, "P6 %u %u 255\n", L, H); for (uint32_t i = 0; i < L*H; i++) fwrite(lu.p + 4*i, 1, 3, o); fclose(o);
    printf("texture %ux%u, %u niveaux : %.2f Mio en mémoire vidéo\n", T, T, N, b.taille/1048576.0);
    vkDestroyPipeline(dev, pipe, 0); vkDestroyShaderModule(dev, et[0].module, 0); vkDestroyShaderModule(dev, et[1].module, 0); vkDestroyPipelineLayout(dev, pl, 0); vkDestroyDescriptorPool(dev, dp, 0); vkDestroyDescriptorSetLayout(dev, dl, 0); vkDestroySampler(dev, ech, 0);
    vkDestroyImageView(dev, vc, 0); for (auto x : v) vkDestroyImageView(dev, x, 0); for (auto & x : {a, b, cible}) { vkDestroyImage(dev, x.i, 0); vkFreeMemory(dev, x.m, 0); } for (auto & x : {tp, lu}) { vkDestroyBuffer(dev, x.b, 0); vkFreeMemory(dev, x.m, 0); }
    vkDestroyCommandPool(dev, pool, 0); vkDestroyDevice(dev, 0); vkDestroyInstance(inst, 0); return 0;
}

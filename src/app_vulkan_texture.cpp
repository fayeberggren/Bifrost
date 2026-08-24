#include "bifrost/app.hpp"

#include <array>
#include <cstring>
#include <stdexcept>

namespace bifrost {

void App::createTextureAtlasDescriptorSetLayout()
{
    VkDescriptorSetLayoutBinding samplerBinding{};
    samplerBinding.binding = 0;
    samplerBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplerBinding.descriptorCount = 1;
    samplerBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    createInfo.bindingCount = 1;
    createInfo.pBindings = &samplerBinding;
    if (vkCreateDescriptorSetLayout(device, &createInfo, nullptr, &textureAtlasDescriptorSetLayout) != VK_SUCCESS) {
        throw std::runtime_error("failed to create UI texture descriptor set layout");
    }
}

void App::createTextureAtlasResources()
{
    for (size_t frameIndex = 0; frameIndex < maxFramesInFlight; ++frameIndex) {
        VkImageCreateInfo imageInfo{};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        imageInfo.extent = {ui::TextureAtlas::extent, ui::TextureAtlas::extent, 1};
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device, &imageInfo, nullptr, &textureAtlasImages[frameIndex]) != VK_SUCCESS) {
            throw std::runtime_error("failed to create UI texture atlas image");
        }

        VkMemoryRequirements memoryRequirements{};
        vkGetImageMemoryRequirements(device, textureAtlasImages[frameIndex], &memoryRequirements);
        VkMemoryAllocateInfo allocationInfo{};
        allocationInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocationInfo.allocationSize = memoryRequirements.size;
        allocationInfo.memoryTypeIndex = findMemoryType(
            memoryRequirements.memoryTypeBits,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        if (vkAllocateMemory(device, &allocationInfo, nullptr, &textureAtlasImageMemories[frameIndex]) != VK_SUCCESS) {
            throw std::runtime_error("failed to allocate UI texture atlas memory");
        }
        if (vkBindImageMemory(
                device,
                textureAtlasImages[frameIndex],
                textureAtlasImageMemories[frameIndex],
                0
            ) != VK_SUCCESS) {
            throw std::runtime_error("failed to bind UI texture atlas memory");
        }

        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = textureAtlasImages[frameIndex];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device, &viewInfo, nullptr, &textureAtlasImageViews[frameIndex]) != VK_SUCCESS) {
            throw std::runtime_error("failed to create UI texture atlas image view");
        }
    }

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_NEAREST;
    samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.maxLod = 0.0f;
    if (vkCreateSampler(device, &samplerInfo, nullptr, &textureAtlasSampler) != VK_SUCCESS) {
        throw std::runtime_error("failed to create UI texture atlas sampler");
    }

    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = static_cast<uint32_t>(maxFramesInFlight);
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = static_cast<uint32_t>(maxFramesInFlight);
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &textureAtlasDescriptorPool) != VK_SUCCESS) {
        throw std::runtime_error("failed to create UI texture atlas descriptor pool");
    }

    std::array<VkDescriptorSetLayout, maxFramesInFlight> layouts{};
    layouts.fill(textureAtlasDescriptorSetLayout);
    VkDescriptorSetAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocateInfo.descriptorPool = textureAtlasDescriptorPool;
    allocateInfo.descriptorSetCount = static_cast<uint32_t>(layouts.size());
    allocateInfo.pSetLayouts = layouts.data();
    if (vkAllocateDescriptorSets(device, &allocateInfo, textureAtlasDescriptorSets.data()) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate UI texture atlas descriptor sets");
    }

    for (size_t frameIndex = 0; frameIndex < maxFramesInFlight; ++frameIndex) {
        VkDescriptorImageInfo imageInfo{};
        imageInfo.sampler = textureAtlasSampler;
        imageInfo.imageView = textureAtlasImageViews[frameIndex];
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet descriptorWrite{};
        descriptorWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        descriptorWrite.dstSet = textureAtlasDescriptorSets[frameIndex];
        descriptorWrite.dstBinding = 0;
        descriptorWrite.descriptorCount = 1;
        descriptorWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptorWrite.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(device, 1, &descriptorWrite, 0, nullptr);
    }
}

void App::destroyTextureAtlasResources()
{
    if (device == VK_NULL_HANDLE) {
        return;
    }

    if (textureAtlasDescriptorPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, textureAtlasDescriptorPool, nullptr);
        textureAtlasDescriptorPool = VK_NULL_HANDLE;
        textureAtlasDescriptorSets.fill(VK_NULL_HANDLE);
    }
    if (textureAtlasSampler != VK_NULL_HANDLE) {
        vkDestroySampler(device, textureAtlasSampler, nullptr);
        textureAtlasSampler = VK_NULL_HANDLE;
    }

    for (size_t frameIndex = 0; frameIndex < maxFramesInFlight; ++frameIndex) {
        if (textureAtlasStagingBuffers[frameIndex] != VK_NULL_HANDLE) {
            vkDestroyBuffer(device, textureAtlasStagingBuffers[frameIndex], nullptr);
            textureAtlasStagingBuffers[frameIndex] = VK_NULL_HANDLE;
        }
        if (textureAtlasStagingMemories[frameIndex] != VK_NULL_HANDLE) {
            vkFreeMemory(device, textureAtlasStagingMemories[frameIndex], nullptr);
            textureAtlasStagingMemories[frameIndex] = VK_NULL_HANDLE;
        }
        if (textureAtlasImageViews[frameIndex] != VK_NULL_HANDLE) {
            vkDestroyImageView(device, textureAtlasImageViews[frameIndex], nullptr);
            textureAtlasImageViews[frameIndex] = VK_NULL_HANDLE;
        }
        if (textureAtlasImages[frameIndex] != VK_NULL_HANDLE) {
            vkDestroyImage(device, textureAtlasImages[frameIndex], nullptr);
            textureAtlasImages[frameIndex] = VK_NULL_HANDLE;
        }
        if (textureAtlasImageMemories[frameIndex] != VK_NULL_HANDLE) {
            vkFreeMemory(device, textureAtlasImageMemories[frameIndex], nullptr);
            textureAtlasImageMemories[frameIndex] = VK_NULL_HANDLE;
        }
        textureAtlasStagingCapacities[frameIndex] = 0;
        textureAtlasImageGenerations[frameIndex] = 0;
        pendingTextureAtlasGenerations[frameIndex] = 0;
        textureAtlasImagesInitialized[frameIndex] = false;
    }
}

void App::prepareTextureAtlasUpload(size_t frameIndex)
{
    const uint64_t generation = textureAtlas.generation();
    if (textureAtlasImageGenerations[frameIndex] == generation) {
        pendingTextureAtlasGenerations[frameIndex] = 0;
        return;
    }

    const std::span<const uint8_t> pixels = textureAtlas.pixels();
    const VkDeviceSize byteCount = pixels.size_bytes();
    if (textureAtlasStagingCapacities[frameIndex] < byteCount) {
        if (textureAtlasStagingBuffers[frameIndex] != VK_NULL_HANDLE) {
            vkDestroyBuffer(device, textureAtlasStagingBuffers[frameIndex], nullptr);
            textureAtlasStagingBuffers[frameIndex] = VK_NULL_HANDLE;
        }
        if (textureAtlasStagingMemories[frameIndex] != VK_NULL_HANDLE) {
            vkFreeMemory(device, textureAtlasStagingMemories[frameIndex], nullptr);
            textureAtlasStagingMemories[frameIndex] = VK_NULL_HANDLE;
        }
        createBuffer(
            byteCount,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            textureAtlasStagingBuffers[frameIndex],
            textureAtlasStagingMemories[frameIndex]
        );
        textureAtlasStagingCapacities[frameIndex] = byteCount;
    }

    void* mapped = nullptr;
    if (vkMapMemory(device, textureAtlasStagingMemories[frameIndex], 0, byteCount, 0, &mapped) != VK_SUCCESS) {
        throw std::runtime_error("failed to map UI texture atlas staging memory");
    }
    std::memcpy(mapped, pixels.data(), pixels.size_bytes());
    vkUnmapMemory(device, textureAtlasStagingMemories[frameIndex]);
    pendingTextureAtlasGenerations[frameIndex] = generation;
}

void App::recordTextureAtlasUpload(VkCommandBuffer commandBuffer, size_t frameIndex)
{
    const uint64_t generation = pendingTextureAtlasGenerations[frameIndex];
    if (generation == 0) {
        return;
    }

    VkImageMemoryBarrier toTransfer{};
    toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toTransfer.srcAccessMask = textureAtlasImagesInitialized[frameIndex] ? VK_ACCESS_SHADER_READ_BIT : 0;
    toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toTransfer.oldLayout = textureAtlasImagesInitialized[frameIndex]
        ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
        : VK_IMAGE_LAYOUT_UNDEFINED;
    toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.image = textureAtlasImages[frameIndex];
    toTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toTransfer.subresourceRange.levelCount = 1;
    toTransfer.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(
        commandBuffer,
        textureAtlasImagesInitialized[frameIndex]
            ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,
        0,
        nullptr,
        0,
        nullptr,
        1,
        &toTransfer
    );

    VkBufferImageCopy copyRegion{};
    copyRegion.bufferRowLength = ui::TextureAtlas::extent;
    copyRegion.bufferImageHeight = textureAtlas.usedHeight();
    copyRegion.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copyRegion.imageSubresource.layerCount = 1;
    copyRegion.imageExtent = {ui::TextureAtlas::extent, textureAtlas.usedHeight(), 1};
    vkCmdCopyBufferToImage(
        commandBuffer,
        textureAtlasStagingBuffers[frameIndex],
        textureAtlasImages[frameIndex],
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1,
        &copyRegion
    );

    VkImageMemoryBarrier toShaderRead = toTransfer;
    toShaderRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toShaderRead.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    toShaderRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toShaderRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(
        commandBuffer,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0,
        0,
        nullptr,
        0,
        nullptr,
        1,
        &toShaderRead
    );

    textureAtlasImagesInitialized[frameIndex] = true;
    textureAtlasImageGenerations[frameIndex] = generation;
    pendingTextureAtlasGenerations[frameIndex] = 0;
}

} // namespace bifrost

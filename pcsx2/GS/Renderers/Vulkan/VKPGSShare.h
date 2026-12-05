// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// (AI-assisted) PS4SX2: what GSDeviceVK hands to paraLLEl-GS so that Granite runs on the same
// VkInstance/VkDevice/VkQueue instead of creating its own (the PS4 driver has no surface or
// swapchain, and the menu and overlay need GSDeviceVK). Filled only when the device is created
// for GSRendererType::ParallelGS in a build with PS4SX2_HAVE_PGS. The create infos describe
// exactly what was enabled; Granite reads them through its Instance/DeviceFactory. Needs proper
// testing on the console.
#pragma once

#include "vulkan/vulkan.h"

#include <vector>

struct VKPGSShare
{
	bool active = false;

	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice physical_device = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	uint32_t queue_family = 0;

	VkApplicationInfo app_info = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	std::vector<const char*> instance_extensions;
	VkInstanceCreateInfo instance_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};

	// Granite gets a copy of the device create info with only the graphics queue (count 1), so it
	// submits to the same VkQueue as GSDeviceVK. The feature chain starts with features2, as Granite
	// requires, and is the same chain the device was created with.
	std::vector<const char*> device_extensions;
	VkDeviceQueueCreateInfo queue_info = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	float queue_priority = 1.0f;
	VkPhysicalDeviceFeatures2 features2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
	VkPhysicalDeviceVulkan11Features vk11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
	VkPhysicalDeviceVulkan12Features vk12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
	VkPhysicalDeviceVulkan13Features vk13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	VkDeviceCreateInfo device_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};

	// Filled by GSRendererPGS: one pre-recorded command buffer with a full memory barrier, put into
	// Granite submissions that would otherwise have no command buffers (see GSRendererPGS.cpp).
	// GSDeviceVK destroys the pool before the device.
	VkCommandPool barrier_pool = VK_NULL_HANDLE;
	VkCommandBuffer barrier_cmd = VK_NULL_HANDLE;
};

VKPGSShare& GetVKPGSShare();

// SPDX-FileCopyrightText: 2024 Hans-Kristian Arntzen
// SPDX-License-Identifier: LGPL-3.0+

#include "GSRendererPGS.h"
#include "GS/GSState.h"
#include "GS.h"
#include "math.hpp"
#include "muglm/muglm_impl.hpp"
#include "shaders/slangmosh.hpp"
#include "PerformanceMetrics.h"
#include "VMManager.h"
#include "command_buffer.hpp"

// Workaround because msbuild is broken when mixing C and C++ it seems ...
#ifdef _MSC_VER
extern "C" {
#include "volk.c"
}
#endif

#ifdef ORBIS_VULKAN
// PS4 port (AI-assisted): RADV is linked into the eboot; its ICD entry point (the window-system layer's wrapper,
// ps4/ps4_vk_wsi.cpp) stands in for the loader, and the display is VideoOut through VK_KHR_display
// (VKSwapChain.cpp). Needs proper testing on the console.
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char* pName);
VkSurfaceKHR CreateOrbisDisplaySurface(VkInstance instance, VkPhysicalDevice physical_device);
#elif defined(PCSX2_PS4)
// (AI-assisted) PS4SX2 (Phoenix fork): RADV is linked into the eboot as well (see VKLoader.cpp), but the
// driver has no VK_KHR_swapchain or VK_KHR_display. Granite therefore runs on GSDeviceVK's own instance,
// device and queue (VKPGSShare.h), and each scanout image is shown through GSDeviceVK (GS.cpp,
// GSPGSPresentImage), together with the menu and overlay. Needs proper testing on the console.
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char* pName);
#include "GS/Renderers/Vulkan/VKPGSShare.h"
// PCSX2's loader (VKLoader.cpp): reloads its global entry points after Granite's volkLoadInstance.
namespace Vulkan
{
	bool LoadVulkanInstanceFunctions(VkInstance instance);
	bool LoadVulkanDeviceFunctions(VkDevice device);
}
// GS.cpp: shows a paraLLEl-GS image through GSDeviceVK (VK_NULL_HANDLE = menu/overlay only).
void GSPGSPresentImage(VkImage image, u32 width, u32 height, VkFormat format, float aspect);

#include <mutex>
#include <unordered_set>
#include <unistd.h>
#include <xmmintrin.h>
#include <orbis/libkernel.h>
#include "ps4/core/ThreadAffinityPS4.h"

// GS.cpp: where the GS thread is, for the paraLLEl-GS watchdog.
void GSPGSStep(const char* step);

// (AI-assisted) Hooks called by paraLLEl-GS's shader precompilation (ps4/vm/pgs-ps4.patch). Those threads
// are created on the GS thread and would inherit its single core (4): there they kept the GS thread from
// running, and the first menu frame never came (PKG-12). They now move to the helper cores at the lowest
// priority. Precompilation is off unless the marker vm-pgs-precompile exists. Needs proper testing.
extern "C" unsigned pgs_ps4_compile_thread_count(unsigned suggested)
{
	(void)suggested;
	return 2;
}

extern "C" void pgs_ps4_compile_thread_start()
{
	PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("PGS compile");
	const int res = scePthreadSetprio(scePthreadSelf(), 767);
	int prio = 0;
	scePthreadGetprio(scePthreadSelf(), &prio);
	Console.WriteLn("paraLLEl-GS: precompile thread on helper cores, priority %d (set result 0x%x)", prio, res);
}

namespace
{
	// (AI-assisted) Phoenix's PS4 Vulkan driver (RADV on its own GNM layer) cannot handle a queue submission
	// without command buffers that waits on a semaphore: RADV then needs DRM sync_file export, which the
	// PS4 layer does not have (ENOSYS), and the device is lost. paraLLEl-GS does exactly that (an empty
	// submission that signals its timeline, picking up Granite's pending waits). Granite and GSDeviceVK
	// also share one queue, so a wait on a timeline semaphore always refers to work submitted earlier to
	// that same queue. This hook, on Granite's own function table:
	// - drops waits on timeline semaphores and puts a pre-recorded command buffer with a full memory
	//   barrier (all commands -> all commands) first in that submission instead; on a single queue that
	//   orders the same work, and the PS4 layer would otherwise block the CPU until the GPU is done;
	// - puts the same command buffer into any other submission that has no command buffers but has
	//   semaphores or the fence, so RADV never takes the empty path.
	// Marker vm-pgs-keep-waits keeps the waits (only empty submissions get the command buffer).
	// Needs proper testing on the console.
	struct PS4SubmitHook
	{
		PFN_vkQueueSubmit2 real_submit2 = nullptr;
		PFN_vkCreateSemaphore real_create_semaphore = nullptr;
		PFN_vkDestroySemaphore real_destroy_semaphore = nullptr;
		VkCommandBuffer barrier_cmd = VK_NULL_HANDLE;
		bool keep_waits = false;

		std::mutex lock;
		std::unordered_set<VkSemaphore> timelines;
		u64 submits = 0;
		u64 injected = 0;
		u64 dropped_waits = 0;
		u32 failures = 0;
	};
	PS4SubmitHook s_submit_hook;

	VKAPI_ATTR VkResult VKAPI_CALL PS4CreateSemaphore(
		VkDevice device, const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks* alloc, VkSemaphore* semaphore)
	{
		const VkResult res = s_submit_hook.real_create_semaphore(device, info, alloc, semaphore);
		if (res != VK_SUCCESS)
			return res;

		for (const VkBaseInStructure* s = static_cast<const VkBaseInStructure*>(info->pNext); s; s = s->pNext)
		{
			if (s->sType == VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO &&
				reinterpret_cast<const VkSemaphoreTypeCreateInfo*>(s)->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE)
			{
				std::lock_guard<std::mutex> guard(s_submit_hook.lock);
				s_submit_hook.timelines.insert(*semaphore);
				break;
			}
		}
		return res;
	}

	VKAPI_ATTR void VKAPI_CALL PS4DestroySemaphore(
		VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks* alloc)
	{
		{
			std::lock_guard<std::mutex> guard(s_submit_hook.lock);
			s_submit_hook.timelines.erase(semaphore);
		}
		s_submit_hook.real_destroy_semaphore(device, semaphore, alloc);
	}

	VKAPI_ATTR VkResult VKAPI_CALL PS4QueueSubmit2(
		VkQueue queue, uint32_t count, const VkSubmitInfo2* submits, VkFence fence)
	{
		PS4SubmitHook& hook = s_submit_hook;
		std::vector<VkSubmitInfo2> infos(submits, submits + count);
		if (infos.empty() && fence != VK_NULL_HANDLE)
			infos.push_back({VK_STRUCTURE_TYPE_SUBMIT_INFO_2});

		std::vector<std::vector<VkSemaphoreSubmitInfo>> waits(infos.size());
		std::vector<std::vector<VkCommandBufferSubmitInfo>> cmds(infos.size());
		u32 dropped = 0, injected = 0;

		for (size_t i = 0; i < infos.size(); i++)
		{
			VkSubmitInfo2& info = infos[i];
			bool need_barrier = false;

			if (!hook.keep_waits && info.waitSemaphoreInfoCount)
			{
				std::lock_guard<std::mutex> guard(hook.lock);
				for (u32 w = 0; w < info.waitSemaphoreInfoCount; w++)
				{
					const VkSemaphoreSubmitInfo& wait = info.pWaitSemaphoreInfos[w];
					if (hook.timelines.count(wait.semaphore))
					{
						need_barrier = true;
						dropped++;
					}
					else
					{
						waits[i].push_back(wait);
					}
				}
				info.waitSemaphoreInfoCount = static_cast<u32>(waits[i].size());
				info.pWaitSemaphoreInfos = waits[i].empty() ? nullptr : waits[i].data();
			}

			const bool last = (i + 1 == infos.size());
			const bool empty_with_sync = info.commandBufferInfoCount == 0 &&
				(info.waitSemaphoreInfoCount || info.signalSemaphoreInfoCount || (last && fence != VK_NULL_HANDLE));
			if ((need_barrier || empty_with_sync) && hook.barrier_cmd != VK_NULL_HANDLE)
			{
				VkCommandBufferSubmitInfo barrier = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
				barrier.commandBuffer = hook.barrier_cmd;
				cmds[i].push_back(barrier);
				cmds[i].insert(cmds[i].end(), info.pCommandBufferInfos, info.pCommandBufferInfos + info.commandBufferInfoCount);
				info.commandBufferInfoCount = static_cast<u32>(cmds[i].size());
				info.pCommandBufferInfos = cmds[i].data();
				injected++;
			}
		}

		// paraLLEl-GS fills mapped buffers with plain or streaming stores (memcpy); on the PS4 that memory is
		// write-combined, so make sure every store has left the CPU before the GPU may read it (GSDeviceVK
		// does the same before its submissions).
		_mm_sfence();
		const VkResult res = hook.real_submit2(queue, static_cast<u32>(infos.size()), infos.data(), fence);

		const u64 n = ++hook.submits;
		hook.injected += injected;
		hook.dropped_waits += dropped;
		if (res != VK_SUCCESS || n <= 8 || (n % 3000) == 0)
		{
			u32 cb = 0, sw = 0, ss = 0;
			for (const VkSubmitInfo2& info : infos)
			{
				cb += info.commandBufferInfoCount;
				sw += info.waitSemaphoreInfoCount;
				ss += info.signalSemaphoreInfoCount;
			}
			if (res != VK_SUCCESS && hook.failures++ >= 4)
				return res;
			Console.WriteLn("paraLLEl-GS: submit %llu: %zu batch(es), %u cmd, %u wait (%u dropped), %u signal, fence %d, "
							"barrier added %u -> %d (totals: %llu barriers, %llu waits dropped)",
				static_cast<unsigned long long>(n), infos.size(), cb, sw, dropped, ss, fence != VK_NULL_HANDLE ? 1 : 0,
				injected, static_cast<int>(res), static_cast<unsigned long long>(hook.injected),
				static_cast<unsigned long long>(hook.dropped_waits));
		}
		return res;
	}

	// Hooks Granite's device table (Context owns it; Device reads it through a pointer) and records the
	// barrier command buffer once per VkDevice.
	bool InstallPS4SubmitHook(Vulkan::Context& context)
	{
		VKPGSShare& share = GetVKPGSShare();
		VolkDeviceTable& table = const_cast<VolkDeviceTable&>(context.get_device_table());
		if (!table.vkQueueSubmit2 || !table.vkCreateSemaphore || !table.vkDestroySemaphore)
		{
			Console.Error("paraLLEl-GS: Granite's device table has no vkQueueSubmit2/vkCreateSemaphore");
			return false;
		}

		if (share.barrier_cmd == VK_NULL_HANDLE)
		{
			VkCommandPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
			pool_info.queueFamilyIndex = share.queue_family;
			VkCommandPool pool = VK_NULL_HANDLE;
			if (table.vkCreateCommandPool(share.device, &pool_info, nullptr, &pool) != VK_SUCCESS)
			{
				Console.Error("paraLLEl-GS: vkCreateCommandPool for the barrier failed");
				return false;
			}
			share.barrier_pool = pool;

			VkCommandBufferAllocateInfo alloc_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
			alloc_info.commandPool = pool;
			alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			alloc_info.commandBufferCount = 1;
			VkCommandBuffer cmd = VK_NULL_HANDLE;
			VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
			begin.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
			if (table.vkAllocateCommandBuffers(share.device, &alloc_info, &cmd) != VK_SUCCESS ||
				table.vkBeginCommandBuffer(cmd, &begin) != VK_SUCCESS)
			{
				Console.Error("paraLLEl-GS: barrier command buffer allocation failed");
				return false;
			}
			VkMemoryBarrier barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
			barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
			table.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
				1, &barrier, 0, nullptr, 0, nullptr);
			if (table.vkEndCommandBuffer(cmd) != VK_SUCCESS)
			{
				Console.Error("paraLLEl-GS: barrier command buffer recording failed");
				return false;
			}
			share.barrier_cmd = cmd;
		}

		PS4SubmitHook& hook = s_submit_hook;
		{
			std::lock_guard<std::mutex> guard(hook.lock);
			hook.timelines.clear();
		}
		hook.real_submit2 = table.vkQueueSubmit2;
		hook.real_create_semaphore = table.vkCreateSemaphore;
		hook.real_destroy_semaphore = table.vkDestroySemaphore;
		hook.barrier_cmd = share.barrier_cmd;
		hook.keep_waits = (access("/data/PS4SX2/vm-pgs-keep-waits", F_OK) == 0);
		hook.submits = hook.injected = hook.dropped_waits = 0;
		hook.failures = 0;
		table.vkQueueSubmit2 = PS4QueueSubmit2;
		table.vkCreateSemaphore = PS4CreateSemaphore;
		table.vkDestroySemaphore = PS4DestroySemaphore;
		Console.WriteLn("paraLLEl-GS: submit hook installed (timeline waits %s)",
			hook.keep_waits ? "kept (vm-pgs-keep-waits)" : "replaced by a barrier");
		return true;
	}

	struct PS4InstanceFactory final : Vulkan::InstanceFactory
	{
		VkInstance create_instance(const VkInstanceCreateInfo *) override { return GetVKPGSShare().instance; }
		const VkInstanceCreateInfo *get_existing_create_info() override { return &GetVKPGSShare().instance_info; }
		bool factory_owns_created_instance() override { return true; }
	};

	struct PS4DeviceFactory final : Vulkan::DeviceFactory
	{
		VkDevice create_device(VkPhysicalDevice, const VkDeviceCreateInfo *) override { return GetVKPGSShare().device; }
		const VkDeviceCreateInfo *get_existing_create_info() override { return &GetVKPGSShare().device_info; }
		bool factory_owns_created_device() override { return true; }
		VkQueue get_queue(uint32_t family_index, uint32_t index) override
		{
			const VKPGSShare &share = GetVKPGSShare();
			return (family_index == share.queue_family && index == 0) ? share.queue : VK_NULL_HANDLE;
		}
	};
}
#endif

#ifdef PCSX2_PS4
// (AI-assisted) Upstream's helper from GSRenderer.cpp, which this fork does not build (it has
// ps4/core/GSRendererPS4.cpp instead). Same logic.
static float GetCurrentAspectRatioFloat(bool is_progressive)
{
	switch (GSConfig.AspectRatio)
	{
		default:
		case AspectRatioType::Stretch:
		case AspectRatioType::RAuto4_3_3_2:
			if (EmuConfig.CurrentCustomAspectRatio > 0.f)
				return EmuConfig.CurrentCustomAspectRatio;
			else if (is_progressive)
				return 3.0f / 2.0f;
			else
				return 4.0f / 3.0f;
		case AspectRatioType::R4_3:
			return 4.0f / 3.0f;
		case AspectRatioType::R16_9:
			return 16.0f / 9.0f;
		case AspectRatioType::R10_7:
			return 10.0f / 7.0f;
	}
}
#endif

using namespace Vulkan;
using namespace ParallelGS;
using namespace Granite;

static void FsrEasuCon(
	float *con0,
	float *con1,
	float *con2,
	float *con3,
	float inputViewportInPixelsX,
	float inputViewportInPixelsY,
	float inputSizeInPixelsX,
	float inputSizeInPixelsY,
	float outputSizeInPixelsX,
	float outputSizeInPixelsY)
{
	// Output integer position to a pixel position in viewport.
	con0[0] = inputViewportInPixelsX / outputSizeInPixelsX;
	con0[1] = inputViewportInPixelsY / outputSizeInPixelsY;
	con0[2] = 0.5f * inputViewportInPixelsX / outputSizeInPixelsX - 0.5f;
	con0[3] = 0.5f * inputViewportInPixelsY / outputSizeInPixelsY - 0.5f;
	con1[0] = 1.0f / inputSizeInPixelsX;
	con1[1] = 1.0f / inputSizeInPixelsY;
	con1[2] = 1.0f / inputSizeInPixelsX;
	con1[3] = -1.0f / inputSizeInPixelsY;
	con2[0] = -1.0f / inputSizeInPixelsX;
	con2[1] = 2.0f / inputSizeInPixelsY;
	con2[2] = 1.0f / inputSizeInPixelsX;
	con2[3] = 2.0f / inputSizeInPixelsY;
	con3[0] = 0.0f / inputSizeInPixelsX;
	con3[1] = 4.0f / inputSizeInPixelsY;
	con3[2] = con3[3] = 0.0f;
}

static void FsrRcasCon(float *con, float sharpness)
{
	sharpness = muglm::exp2(-sharpness);
	uint32_t half = floatToHalf(sharpness);
	con[0] = sharpness;
	uint32_t halves = half | (half << 16);
	memcpy(&con[1], &halves, sizeof(halves));
	con[2] = 0.0f;
	con[3] = 0.0f;
}

void GSRendererPGS::render_fsr(CommandBuffer &cmd, const ImageView &view)
{
	cmd.image_barrier(*fsr_render_target,
		VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);

	RenderPassInfo rp = {};
	rp.num_color_attachments = 1;
	rp.color_attachments[0] = &fsr_render_target->get_view();
	rp.store_attachments = 1u << 0;

	cmd.begin_render_pass(rp);
	{
		struct Constants
		{
			float params[4][4];
		} constants;


		auto width = float(view.get_image().get_width());
		auto height = float(view.get_image().get_height());
		auto *params = cmd.allocate_typed_constant_data<Constants>(1, 0, 1);
		FsrEasuCon(constants.params[0], constants.params[1], constants.params[2], constants.params[3],
			width, height, width, height, cmd.get_viewport().width, cmd.get_viewport().height);
		*params = constants;

		struct Push
		{
			float width, height;
		} push;

		push.width = cmd.get_viewport().width;
		push.height = cmd.get_viewport().height;
		cmd.push_constants(&push, 0, sizeof(push));

		const vec2 vertex_data[] = { vec2(-1.0f, -1.0f), vec2(-1.0f, 3.0f), vec2(3.0f, -1.0f) };
		memcpy(cmd.allocate_vertex_data(0, sizeof(vertex_data), sizeof(vec2)), vertex_data, sizeof(vertex_data));
		cmd.set_vertex_attrib(0, 0, VK_FORMAT_R32G32_SFLOAT, 0);

		cmd.set_texture(0, 0, view, StockSampler::NearestClamp);

		cmd.set_program(upscale_program);
		cmd.set_opaque_state();
		cmd.set_depth_test(false, false);
		cmd.draw(3);
	}
	cmd.end_render_pass();

	cmd.image_barrier(*fsr_render_target,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void GSRendererPGS::render_rcas(CommandBuffer &cmd, const ImageView &view,
                                float offset_x, float offset_y,
                                float width, float height)
{
	struct Constants
	{
		float params[4];
		int32_t range[4];
	} constants;

	FsrRcasCon(constants.params, 0.5f);
	constants.range[0] = 0;
	constants.range[1] = 0;
	constants.range[2] = int(view.get_view_width()) - 1;
	constants.range[3] = int(view.get_view_height()) - 1;
	auto *params = cmd.allocate_typed_constant_data<Constants>(1, 0, 1);
	*params = constants;

	const vec2 vertex_data[] = { vec2(-1.0f, -1.0f), vec2(-1.0f, 3.0f), vec2(3.0f, -1.0f) };
	memcpy(cmd.allocate_vertex_data(0, sizeof(vertex_data), sizeof(vec2)), vertex_data, sizeof(vertex_data));
	cmd.set_vertex_attrib(0, 0, VK_FORMAT_R32G32_SFLOAT, 0);
	cmd.set_srgb_texture(0, 0, view);
	cmd.set_sampler(0, 0, Vulkan::StockSampler::NearestClamp);
	cmd.set_opaque_state();
	cmd.set_depth_test(false, false);
	cmd.set_program(sharpen_program);

	struct Push
	{
		float width, height;
	} push;

	push.width = width;
	push.height = height;
	cmd.push_constants(&push, 0, sizeof(push));

	cmd.set_viewport({ offset_x, offset_y, width, height, 0.0f, 1.0f });
	cmd.draw(3);
}

void GSRendererPGS::render_blit(CommandBuffer &cmd, const ImageView &view,
                                float offset_x, float offset_y,
                                float width, float height)
{
	cmd.set_srgb_texture(0, 0, view);
	cmd.set_sampler(0, 0, GSConfig.LinearPresent != GSPostBilinearMode::Off ?
	                      Vulkan::StockSampler::LinearClamp : Vulkan::StockSampler::NearestClamp);
	cmd.set_opaque_state();
	cmd.set_depth_test(false, false);
	cmd.set_program(blit_program);

	cmd.set_viewport({ offset_x, offset_y, width, height, 0.0f, 1.0f });
	cmd.draw(3);
}

GSRendererPGS::GSRendererPGS(u8 *basemem)
	: priv(reinterpret_cast<PrivRegisterState *>(basemem))
{
	wsi.set_backbuffer_format(BackbufferFormat::sRGB);
}

u8 *GSRendererPGS::GetRegsMem()
{
	return reinterpret_cast<u8 *>(priv);
}

struct ParsedSuperSampling
{
	SuperSampling super_sampling;
	bool ordered;
};

static ParsedSuperSampling parse_super_sampling_options(u8 super_sampling)
{
	ParsedSuperSampling parsed = {};

	if (super_sampling > 5)
		super_sampling = 5;

	parsed.ordered = super_sampling == 3;

	if (super_sampling >= 3)
		super_sampling--;
	parsed.super_sampling = SuperSampling(1u << super_sampling);

	return parsed;
}

Vulkan::Device &GSRendererPGS::get_device()
{
#ifdef PCSX2_PS4
	return *ps4_device;
#else
	return wsi.get_device();
#endif
}

#ifdef PCSX2_PS4
bool GSRendererPGS::InitPS4()
{
	const VKPGSShare &share = GetVKPGSShare();
	if (!share.active || !share.device)
	{
		Console.Error("paraLLEl-GS: the Vulkan device was not created for paraLLEl-GS (see 'PGS share' lines)");
		return false;
	}

	if (!Context::init_loader(vk_icdGetInstanceProcAddr, true))
	{
		Console.Error("paraLLEl-GS: Granite loader init failed");
		return false;
	}

	ps4_instance_factory = std::make_unique<PS4InstanceFactory>();
	ps4_device_factory = std::make_unique<PS4DeviceFactory>();
	ps4_context = Util::make_handle<Context>();
	ps4_context->set_instance_factory(ps4_instance_factory.get());
	ps4_context->set_device_factory(ps4_device_factory.get());
	ps4_context->set_application_info(&share.app_info);
	ps4_context->set_num_thread_indices(1);

	// Post-mortem: breadcrumbs (buffer markers) if GSDeviceVK enabled VK_AMD_buffer_marker, see GSDeviceVK.cpp.
	const ContextCreationFlags flags = CONTEXT_CREATION_ENABLE_PUSH_DESCRIPTOR_BIT |
	                                   (access("/data/PS4SX2/vm-pgs-no-breadcrumbs", F_OK) != 0 ?
	                                           CONTEXT_CREATION_ENABLE_POST_MORTEM_BIT : 0);
	const bool instance_ok = ps4_context->init_instance(nullptr, 0, flags);
	const bool device_ok = instance_ok && ps4_context->init_device(share.physical_device, VK_NULL_HANDLE, nullptr, 0, flags);

	// Granite's volkLoadInstance() replaced the global entry points; give GSDeviceVK its own back.
	const bool restored = Vulkan::LoadVulkanInstanceFunctions(share.instance) &&
	                      Vulkan::LoadVulkanDeviceFunctions(share.device);
	Console.WriteLn("paraLLEl-GS: Granite context instance=%d device=%d, PCSX2 entry points restored=%d",
		instance_ok, device_ok, restored);
	if (!device_ok)
		return false;

	// Before Granite's Device exists, so all of its semaphores and submissions go through the hook.
	if (!InstallPS4SubmitHook(*ps4_context))
		return false;

	ps4_device = Util::make_handle<Device>();
	ps4_device->set_context(*ps4_context);
	Console.WriteLn("paraLLEl-GS: Granite device on GSDeviceVK's VkDevice (queue family %u)", share.queue_family);
	return true;
}
#endif

bool GSRendererPGS::Init()
{
#ifdef PCSX2_PS4
	if (!InitPS4())
		return false;
#else
	// Always force the reload, since the other backends may clobber the volk pointers.
#if defined(ORBIS_VULKAN) || defined(PCSX2_PS4)
	if (!Context::init_loader(vk_icdGetInstanceProcAddr, true))
		return false;
#else
	if (!Context::init_loader(nullptr, true))
		return false;
#endif

	wsi.set_platform(this);
	wsi.set_frame_duplication_aware(true);
	bool ret = wsi.init_simple(1, {});
	if (!ret)
		return false;
#endif

	// We will cycle through many memory contexts per frame most likely.
	get_device().init_frame_contexts(12);

	ResourceLayout layout;
	Shaders<> suite(get_device(), layout, 0);
	upscale_program = get_device().request_program(suite.upscale_vert, suite.upscale_frag);
	sharpen_program = get_device().request_program(suite.sharpen_vert, suite.sharpen_frag);
	blit_program = get_device().request_program(suite.quad, suite.blit);

	GSOptions opts = {};
	opts.vram_size = GSLocalMemory::m_vmsize;

	auto parsed = parse_super_sampling_options(GSConfig.PGSSuperSampling);
	opts.super_sampling = parsed.super_sampling;
	opts.ordered_super_sampling = parsed.ordered;

	opts.dynamic_super_sampling = true;
	opts.super_sampled_textures = GSConfig.PGSSuperSampleTextures != 0;
#ifdef PCSX2_PS4
	// paraLLEl-GS reads this in GSRenderer::init (kick_compilation_tasks).
	const bool precompile = (access("/data/PS4SX2/vm-pgs-precompile", F_OK) == 0);
	setenv("PGS_SKIP_COMPILATION_TASKS", precompile ? "0" : "1", 1);
	Console.WriteLn("paraLLEl-GS: shader precompilation %s", precompile ?
		"on, 2 threads on the helper cores (vm-pgs-precompile)" : "off, shaders are compiled when first needed");
#endif
	if (!iface.init(&get_device(), opts))
	{
		Console.Error("paraLLEl-GS: GSInterface init failed (driver requirements?)");
		return false;
	}
	Console.WriteLn("paraLLEl-GS: ready (super sampling setting %u, high-res scanout %u)",
		GSConfig.PGSSuperSampling, GSConfig.PGSHighResScanout);

	current_super_sampling = opts.super_sampling;
	current_ordered_super_sampling = opts.ordered_super_sampling;
	current_super_sample_textures = opts.super_sampled_textures;

	Hacks hacks;
	hacks.disable_mipmaps = GSConfig.PGSDisableMipmaps != 0;
	hacks.unsynced_readbacks = GSConfig.PGSDisableReadbackSync != 0;
	hacks.backbuffer_promotion = GSConfig.PGSSharpBackbuffer != 0;
	hacks.allow_blend_demote = GSConfig.PGSBlendDemotion != 0;
	iface.set_hacks(hacks);

	return true;
}

void GSRendererPGS::Reset(bool /*hardware_reset*/)
{
	iface.reset_context_state();
}

void GSRendererPGS::UpdateConfig()
{
	auto parsed = parse_super_sampling_options(GSConfig.PGSSuperSampling);

	if (parsed.super_sampling != current_super_sampling || parsed.ordered != current_ordered_super_sampling ||
	    current_super_sample_textures != bool(GSConfig.PGSSuperSampleTextures))
	{
		iface.set_super_sampling_rate(parsed.super_sampling, parsed.ordered, GSConfig.PGSSuperSampleTextures != 0);
		current_super_sampling = parsed.super_sampling;
		current_ordered_super_sampling = parsed.ordered;
		current_super_sample_textures = GSConfig.PGSSuperSampleTextures != 0;
	}

	Hacks hacks;
	hacks.disable_mipmaps = GSConfig.PGSDisableMipmaps != 0;
	hacks.unsynced_readbacks = GSConfig.PGSDisableReadbackSync != 0;
	hacks.backbuffer_promotion = GSConfig.PGSSharpBackbuffer != 0;
	hacks.allow_blend_demote = GSConfig.PGSBlendDemotion != 0;
	iface.set_hacks(hacks);
}

int GSRendererPGS::GetSaveStateSize(int version)
{
	return GSState::GetSaveStateSize(version);
}

static void write_data(u8*& dst, const void* src, size_t size)
{
	memcpy(dst, src, size);
	dst += size;
}

template <typename T>
static void write_reg(u8*& data, T t)
{
	write_data(data, &t, sizeof(t));
}

static void read_data(const u8*& src, void* dst, size_t size)
{
	memcpy(dst, src, size);
	src += size;
}

template <typename T>
static void read_reg(const u8*& src, T &t)
{
	read_data(src, &t, sizeof(t));
}

int GSRendererPGS::Freeze(freezeData* data, bool sizeonly)
{
	constexpr uint32_t version = 8; // v9 doesn't add anything meaningful for us.
	if (sizeonly)
	{
		data->size = GetSaveStateSize(version);
		return 0;
	}

	if (!data->data || data->size < GetSaveStateSize(version))
		return -1;

	const void *vram = iface.map_vram_read(0, GSLocalMemory::m_vmsize);
	auto &regs = iface.get_register_state();

	u8 *ptr = data->data;

	write_reg(ptr, version);
	write_reg(ptr, regs.prim);
	write_reg(ptr, regs.prmodecont);
	write_reg(ptr, regs.texclut);
	write_reg(ptr, regs.scanmsk);
	write_reg(ptr, regs.texa);
	write_reg(ptr, regs.fogcol);
	write_reg(ptr, regs.dimx);
	write_reg(ptr, regs.dthe);
	write_reg(ptr, regs.colclamp);
	write_reg(ptr, regs.pabe);
	write_reg(ptr, regs.bitbltbuf);
	write_reg(ptr, regs.trxdir);
	write_reg(ptr, regs.trxpos);
	write_reg(ptr, regs.trxreg);
	write_reg(ptr, regs.trxreg); // Dummy value

	for (const auto &ctx : regs.ctx)
	{
		write_reg(ptr, ctx.xyoffset);
		write_reg(ptr, ctx.tex0);
		write_reg(ptr, ctx.tex1);
		write_reg(ptr, ctx.clamp);
		write_reg(ptr, ctx.miptbl_1_3);
		write_reg(ptr, ctx.miptbl_4_6);
		write_reg(ptr, ctx.scissor);
		write_reg(ptr, ctx.alpha);
		write_reg(ptr, ctx.test);
		write_reg(ptr, ctx.fba);
		write_reg(ptr, ctx.frame);
		write_reg(ptr, ctx.zbuf);
	}

	write_reg(ptr, regs.rgbaq);
	write_reg(ptr, regs.st);
	write_reg(ptr, regs.uv.words[0]);
	write_reg(ptr, regs.fog.words[0]);
	// XYZ register, fill with dummy.
	write_reg(ptr, Reg64<XYZBits>{0});

	write_reg(ptr, UINT32_MAX); // Dummy GIFReg
	write_reg(ptr, UINT32_MAX);

	// Dummy transfer X/Y
	write_reg(ptr, uint32_t(0));
	write_reg(ptr, uint32_t(0));

	// v9 adds a lot more dummy stuff here which we don't care about

	write_data(ptr, vram, GSLocalMemory::m_vmsize);

	// 4 GIF paths
	for (int i = 0; i < 4; i++)
	{
		auto gif_path = iface.get_gif_path(i);
		gif_path.tag.NLOOP -= gif_path.loop;
		write_data(ptr, &gif_path.tag, sizeof(gif_path.tag));
		write_reg(ptr, gif_path.reg);
	}

	// internal_Q
	write_reg(ptr, regs.internal_q);
	return 0;
}

int GSRendererPGS::Defrost(freezeData* data)
{
	constexpr uint32_t expected_version = 8; // v9 doesn't add anything meaningful for us.

	if (!data || !data->data || data->size == 0)
		return -1;

	if (data->size < GetSaveStateSize(expected_version))
		return -1;

	const u8* ptr = data->data;
	auto &regs = iface.get_register_state();

	u32 version;
	read_reg(ptr, version);

	if (version != expected_version && version != GSState::STATE_VERSION)
	{
		Console.Error("GS: Savestate version is incompatible.  Load aborted.");
		return -1;
	}

	read_reg(ptr, regs.prim);
	read_reg(ptr, regs.prmodecont);
	read_reg(ptr, regs.texclut);
	read_reg(ptr, regs.scanmsk);
	read_reg(ptr, regs.texa);
	read_reg(ptr, regs.fogcol);
	read_reg(ptr, regs.dimx);
	read_reg(ptr, regs.dthe);
	read_reg(ptr, regs.colclamp);
	read_reg(ptr, regs.pabe);
	read_reg(ptr, regs.bitbltbuf);
	read_reg(ptr, regs.trxdir);
	read_reg(ptr, regs.trxpos);
	read_reg(ptr, regs.trxreg);
	// Dummy value
	ptr += sizeof(uint64_t);

	for (auto &ctx : regs.ctx)
	{
		read_reg(ptr, ctx.xyoffset);
		read_reg(ptr, ctx.tex0);
		read_reg(ptr, ctx.tex1);
		read_reg(ptr, ctx.clamp);
		read_reg(ptr, ctx.miptbl_1_3);
		read_reg(ptr, ctx.miptbl_4_6);
		read_reg(ptr, ctx.scissor);
		read_reg(ptr, ctx.alpha);
		read_reg(ptr, ctx.test);
		read_reg(ptr, ctx.fba);
		read_reg(ptr, ctx.frame);
		read_reg(ptr, ctx.zbuf);
	}

	read_reg(ptr, regs.rgbaq);
	read_reg(ptr, regs.st);
	read_reg(ptr, regs.uv.words[0]);
	read_reg(ptr, regs.fog.words[0]);
	// XYZ register, fill with dummy.
	ptr += sizeof(uint64_t);

	// Dummy GIFReg
	ptr += 2 * sizeof(uint32_t);

	// Dummy transfer X/Y
	ptr += 2 * sizeof(uint32_t);

	if (version >= 9)
	{
		// Dummy transfer params. Just skip those until we know what to do about them.
		ptr += GetSaveStateSize(version) - GetSaveStateSize(expected_version);
	}

	void *vram = iface.map_vram_write(0, GSLocalMemory::m_vmsize);
	read_data(ptr, vram, GSLocalMemory::m_vmsize);
	iface.end_vram_write(0, GSLocalMemory::m_vmsize);

	// 4 GIF paths
	for (int i = 0; i < 4; i++)
	{
		auto gif_path = iface.get_gif_path(i);
		gif_path.tag.NLOOP -= gif_path.loop;
		read_data(ptr, &gif_path.tag, sizeof(gif_path.tag));
		gif_path.loop = 0;
		read_reg(ptr, gif_path.reg);
	}

	// internal_Q
	read_reg(ptr, iface.get_register_state().internal_q);

	iface.clobber_register_state();
	return 0;
}

void GSRendererPGS::VSync(u32 field, bool registers_written)
{
	if (dump)
	{
		if (dump->VSync(field, dump_frames == 0, reinterpret_cast<GSPrivRegSet *>(priv)))
			dump.reset();
		else if (dump_frames != 0)
			dump_frames--;
	}

#ifdef PCSX2_PS4
	GSPGSStep("vsync: GS work and scanout");
#endif
	iface.flush();
	iface.get_priv_register_state() = *priv;

	VSyncInfo info = {};

	info.phase = field;

	// Apparently this is needed for some games. It's set by game-fixes.
	// I assume this problem exists at a higher level than whatever GS controls, so we'll just
	// apply this hack too.
	if (GSConfig.InterlaceMode != GSInterlaceMode::Automatic)
		info.phase ^= (static_cast<int>(GSConfig.InterlaceMode) - 2) & 1;

	info.anti_blur = GSConfig.PCRTCAntiBlur;
	info.force_progressive = true;
	info.overscan = GSConfig.PCRTCOverscan;
	info.crtc_offsets = GSConfig.PCRTCOffsets;
	info.dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
	info.dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	info.dst_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	// The scaling blur is technically a blur ...
	info.adapt_to_internal_horizontal_resolution = GSConfig.PCRTCAntiBlur;
	info.raw_circuit_scanout = true;
	info.high_resolution_scanout = GSConfig.PGSHighResScanout != 0;

	auto stats = iface.consume_flush_stats();
	bool frame_is_duped = !registers_written && stats.num_render_passes == 0 && stats.num_copies == 0 && iface.vsync_can_skip(info);

	// Don't waste GPU time scanning out the same thing twice.
	if (!frame_is_duped || !vsync.image)
		vsync = iface.vsync(info);

#ifdef PCSX2_PS4
	{
		// (AI-assisted) Submit Granite's work, then let GSDeviceVK draw the image (same queue, so the
		// image's final barrier to fragment-shader reads covers GSDeviceVK's later submission).
		if (vsync.image)
		{
			last_internal_width = vsync.internal_width;
			last_internal_height = vsync.internal_height;
			if (vsync.high_resolution_scanout)
			{
				last_internal_width *= 2;
				last_internal_height *= 2;
			}
		}

		Device &dev = get_device();
		GSPGSStep("vsync: flush_frame");
		dev.flush_frame();

		static u32 s_logged_frames = 0;
		if (s_logged_frames < 3 || (s_logged_frames % 600) == 0)
		{
			Console.WriteLn("paraLLEl-GS: vsync %u image=%s %ux%u format=%d internal %ux%u mode %ux%u", s_logged_frames,
				vsync.image ? "yes" : "no", vsync.image ? vsync.image->get_width() : 0,
				vsync.image ? vsync.image->get_height() : 0, vsync.image ? int(vsync.image->get_format()) : 0,
				vsync.internal_width, vsync.internal_height, vsync.mode_width, vsync.mode_height);
		}
		s_logged_frames++;

		if (vsync.image)
		{
			float game_aspect = GetCurrentAspectRatioFloat(priv->smode1.CMOD == 0);
			if (vsync.mode_width && vsync.mode_height)
			{
				const float horizontal_scanout_ratio = float(vsync.internal_width) / float(vsync.mode_width);
				const float vertical_scanout_ratio = float(vsync.internal_height) / float(vsync.mode_height);
				if (vertical_scanout_ratio > 0.0f)
					game_aspect *= horizontal_scanout_ratio / vertical_scanout_ratio;
			}
			GSPGSPresentImage(vsync.image->get_image(), vsync.image->get_width(), vsync.image->get_height(),
				vsync.image->get_format(), game_aspect);
		}
		else
		{
			GSPGSPresentImage(VK_NULL_HANDLE, 0, 0, VK_FORMAT_UNDEFINED, 0.0f);
		}

		GSPGSStep("vsync: next_frame_context");
		dev.next_frame_context();
		GSPGSStep("idle");
		PerformanceMetrics::Update(registers_written, stats.num_render_passes != 0, false);
		return;
	}
#endif

	// Experimental heuristic. If running on an iGPU / APU, we're quite wary about draining the GPU for work
	// in GPU bound scenarios. This should keep the GPU better fed at the cost of a little more latency.
	if (wsi.get_device().get_gpu_properties().deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU &&
	    frame_is_duped && !GSConfig.SkipDuplicateFrames)
	{
		wsi.set_next_present_is_duplicated();
	}

	if (GSConfig.SkipDuplicateFrames && has_presented_in_current_swapchain && frame_is_duped)
	{
		PerformanceMetrics::Update(false, false, true);
		return;
	}

	if (vsync.image)
	{
		last_internal_width = vsync.internal_width;
		last_internal_height = vsync.internal_height;
		if (vsync.high_resolution_scanout)
		{
			last_internal_width *= 2;
			last_internal_height *= 2;
		}
	}

	if (!has_wsi_begin_frame)
		has_wsi_begin_frame = wsi.begin_frame();

	if (!has_wsi_begin_frame)
		return;

	auto &dev = wsi.get_device();

	float vp_offset_x = 0.0f;
	float vp_offset_y = 0.0f;
	float vp_width = 0.0f;
	float vp_height = 0.0f;

	if (GSConfig.LinearPresent != GSPostBilinearMode::BilinearSharp || !vsync.image)
		fsr_render_target.reset();

	bool fsr_render_is_valid = frame_is_duped && bool(fsr_render_target);

	if (vsync.image)
	{
		uint32_t fsr_width = dev.get_swapchain_view().get_view_width();
		uint32_t fsr_height = dev.get_swapchain_view().get_view_height();
		uint32_t new_width = fsr_width;
		uint32_t new_height = fsr_height;

		float display_aspect = float(fsr_width) / float(fsr_height);
		float game_aspect = GetCurrentAspectRatioFloat(priv->smode1.CMOD == 0);

		float horizontal_scanout_ratio = float(vsync.internal_width) / float(vsync.mode_width);
		float vertical_scanout_ratio = float(vsync.internal_height) / float(vsync.mode_height);
		game_aspect *= horizontal_scanout_ratio / vertical_scanout_ratio;

		if (display_aspect > game_aspect)
			new_width = uint32_t(std::round(float(fsr_height) * game_aspect));
		else
			new_height = uint32_t(std::round(float(fsr_width) / game_aspect));

		// This won't preserve the aspect ratio necessarily, but eh.
		if (GSConfig.IntegerScaling)
		{
			new_width -= new_width % vsync.image->get_width();
			new_height -= new_height % vsync.image->get_height();
			if (new_width == 0)
				new_width = fsr_width;
			if (new_height == 0)
				new_height = fsr_height;
		}

		vp_offset_x = std::round(0.5f * float(fsr_width - new_width));
		fsr_width = new_width;
		vp_offset_y = std::round(0.5f * float(fsr_height - new_height));
		fsr_height = new_height;

		// Safeguard against ridiculous situations.
		if (!fsr_width)
			fsr_width = 1;
		if (!fsr_height)
			fsr_height = 1;

		vp_width = float(fsr_width);
		vp_height = float(fsr_height);

		if (GSConfig.LinearPresent == GSPostBilinearMode::BilinearSharp)
		{
			if (!fsr_render_target || fsr_render_target->get_width() != fsr_width || fsr_render_target->get_height() != fsr_height)
			{
				auto fsr_info = ImageCreateInfo::render_target(fsr_width, fsr_height, VK_FORMAT_R8G8B8A8_UNORM);
				fsr_info.initial_layout = VK_IMAGE_LAYOUT_UNDEFINED;
				fsr_info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
				fsr_info.misc |= IMAGE_MISC_MUTABLE_SRGB_BIT;
				fsr_render_target = dev.create_image(fsr_info);
				fsr_render_is_valid = false;
			}
		}
	}

	auto cmd = dev.request_command_buffer();
	// No need to do the upscaling twice when duping frames.
	if (vsync.image && fsr_render_target && !fsr_render_is_valid)
		render_fsr(*cmd, vsync.image->get_view());
	cmd->begin_render_pass(dev.get_swapchain_render_pass(SwapchainRenderPass::ColorOnly));
	if (vsync.image)
	{
		// The RCAS pass is basically free.
		if (fsr_render_target)
			render_rcas(*cmd, fsr_render_target->get_view(), vp_offset_x, vp_offset_y, vp_width, vp_height);
		else
			render_blit(*cmd, vsync.image->get_view(), vp_offset_x, vp_offset_y, vp_width, vp_height);
	}
	cmd->end_render_pass();
	dev.submit(cmd);

	wsi.end_frame();
	has_wsi_begin_frame = false;
	// For pacing purposes.
	has_wsi_begin_frame = wsi.begin_frame();
	has_presented_in_current_swapchain = true;

	PerformanceMetrics::Update(registers_written, stats.num_render_passes != 0, false);
}

void GSRendererPGS::Transfer(const u8* mem, u32 size)
{
	size *= 16;
	iface.gif_transfer(3, mem, size);
	if (dump)
		dump->Transfer(3, mem, size);
}

void GSRendererPGS::ReadFIFO(u8 *mem, u32 size)
{
	iface.read_transfer_fifo(mem, size);
	if (dump)
		dump->ReadFIFO(size);
}

void GSRendererPGS::GetInternalResolution(int *width, int *height)
{
	*width = int(last_internal_width);
	*height = int(last_internal_height);
}

bool GSRendererPGS::UpdateWindow()
{
	iface.flush();

	std::optional<WindowInfo> window = Host::AcquireRenderWindow(true);
	if (window.has_value())
	{
		window_info = window.value();
		wsi.deinit_surface_and_swapchain();
		return wsi.init_surface_swapchain();
	}
	else
		return false;
}

void GSRendererPGS::ResizeWindow(int width, int height, float /*scale*/)
{
	resize = true;
	window_info.surface_width = width;
	window_info.surface_height = height;
	// TODO: No idea what to do about scale.
}

const WindowInfo &GSRendererPGS::GetWindowInfo() const
{
	return window_info;
}

void GSRendererPGS::SetVSyncMode(GSVSyncMode mode, bool /*allow_present_throttle*/)
{
	if (mode == GSVSyncMode::FIFO)
		wsi.set_present_mode(PresentMode::SyncToVBlank);
	else if (mode == GSVSyncMode::Mailbox)
		wsi.set_present_mode(PresentMode::UnlockedNoTearing);
	else
		wsi.set_present_mode(PresentMode::UnlockedMaybeTear);
	// Unknown what allow_present_throttle means.
}

VkSurfaceKHR GSRendererPGS::create_surface(VkInstance instance, VkPhysicalDevice gpu)
{
	if (window_info.type == WindowInfo::Type::Surfaceless)
	{
		std::optional<WindowInfo> window = Host::AcquireRenderWindow(true);
		if (window.has_value())
			window_info = window.value();
	}

	if (window_info.type == WindowInfo::Type::Surfaceless)
		return VK_NULL_HANDLE;

#ifdef ORBIS_VULKAN
	return CreateOrbisDisplaySurface(instance, gpu);
#elif defined(PCSX2_PS4)
	(void)instance;
	(void)gpu;
	Console.Warning("paraLLEl-GS: no PS4 display surface yet (VideoOut hookup is step B3)");
	return VK_NULL_HANDLE;
#endif

#if defined(X11_API)
	if (window_info.type == WindowInfo::Type::X11)
	{
		VkXlibSurfaceCreateInfoKHR info = { VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR };
		info.dpy = static_cast<Display *>(window_info.display_connection);
		info.window = reinterpret_cast<Window>(window_info.window_handle);
		VkSurfaceKHR surface;
		if (vkCreateXlibSurfaceKHR(instance, &info, nullptr, &surface) == VK_SUCCESS)
			return surface;
	}
#endif
#if defined(WAYLAND_API)
	if (window_info.type == WindowInfo::Type::Wayland)
	{
		VkWaylandSurfaceCreateInfoKHR info = { VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR };
		info.display = static_cast<wl_display *>(window_info.display_connection);
		info.surface = static_cast<wl_surface *>(window_info.window_handle);
		VkSurfaceKHR surface;
		if (vkCreateWaylandSurfaceKHR(instance, &info, nullptr, &surface) == VK_SUCCESS)
			return surface;
	}
#endif
#if defined(_WIN32)
	if (window_info.type == WindowInfo::Type::Win32)
	{
		VkWin32SurfaceCreateInfoKHR info = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
		info.hwnd = static_cast<HWND>(window_info.window_handle);
		VkSurfaceKHR surface;
		if (vkCreateWin32SurfaceKHR(instance, &info, nullptr, &surface) == VK_SUCCESS)
			return surface;
	}
#endif

	return VK_NULL_HANDLE;
}

void GSRendererPGS::destroy_surface(VkInstance instance, VkSurfaceKHR surface)
{
	WSIPlatform::destroy_surface(instance, surface);
}

std::vector<const char *> GSRendererPGS::get_instance_extensions()
{
	return {
		VK_KHR_SURFACE_EXTENSION_NAME,
#if defined(ORBIS_VULKAN)
		VK_KHR_DISPLAY_EXTENSION_NAME,
#endif
#if defined(X11_API)
		VK_KHR_XLIB_SURFACE_EXTENSION_NAME,
#endif
#if defined(WAYLAND_API)
		VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
#endif
#if defined(_WIN32)
		VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#endif
	};
}

std::vector<const char *> GSRendererPGS::get_device_extensions()
{
	return { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
}

bool GSRendererPGS::alive(WSI &)
{
	return true;
}

uint32_t GSRendererPGS::get_surface_width()
{
	return window_info.surface_width;
}

uint32_t GSRendererPGS::get_surface_height()
{
	return window_info.surface_height;
}

void GSRendererPGS::poll_input()
{
	// Dummy, we don't care about input here.
}

void GSRendererPGS::poll_input_async(Granite::InputTrackerHandler *)
{
	// Dummy, we don't care about input here.
}

void GSRendererPGS::event_swapchain_destroyed()
{
	WSIPlatform::event_swapchain_destroyed();
	has_wsi_begin_frame = false;
	has_presented_in_current_swapchain = false;
}

void GSRendererPGS::QueueSnapshot(const std::string &path, u32 gsdump_frames)
{
#ifdef PCSX2_PS4
	// (AI-assisted) GS dumps are not built for PS4SX2.
	(void)path;
	(void)gsdump_frames;
	Console.Warning("paraLLEl-GS: GS dumps are not available on PS4");
	return;
#endif
	freezeData fd = {0, nullptr};
	Freeze(&fd, true);
	fd.data = new u8[fd.size];
	Freeze(&fd, false);

	if (GSConfig.GSDumpCompression == GSDumpCompressionMethod::Uncompressed)
	{
		dump = GSDumpBase::CreateUncompressedDump(path, VMManager::GetDiscSerial(),
		                                          VMManager::GetDiscCRC(), 0, 0,
		                                          nullptr, fd, reinterpret_cast<GSPrivRegSet *>(priv));
	}
	else if (GSConfig.GSDumpCompression == GSDumpCompressionMethod::LZMA)
	{
		dump = GSDumpBase::CreateXzDump(path, VMManager::GetDiscSerial(),
		                                VMManager::GetDiscCRC(), 0, 0,
		                                nullptr, fd, reinterpret_cast<GSPrivRegSet *>(priv));
	}
	else
	{
		dump = GSDumpBase::CreateZstDump(path, VMManager::GetDiscSerial(),
		                                 VMManager::GetDiscCRC(), 0, 0,
		                                 nullptr, fd, reinterpret_cast<GSPrivRegSet *>(priv));
	}

	dump_frames = gsdump_frames;
	delete[] fd.data;
}

const VkApplicationInfo *GSRendererPGS::get_application_info()
{
	static const VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr,
	                                       "pcsx2", 0, "Granite", 0, VK_API_VERSION_1_3 };
	return &app;
}

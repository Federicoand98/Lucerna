#include "Render/Svgf.h"
#include "Core/Paths.h"

#include <cstring>

namespace Lucerna {

	namespace {
		// Must match the SvgfFrame block of SvgfTemporal.comp (std140).
		struct SvgfFrame {
			glm::mat4 InverseProjection;
			glm::mat4 InverseView;
			glm::mat4 PrevViewProjection;
			glm::vec3 CameraPosition;
			int HasHistory;
			glm::vec3 PrevCameraPosition;
			int CameraMoved;
			float Alpha;
			int Padding[3];
		};
		static_assert(sizeof(SvgfFrame) == 240, "SvgfFrame must match the std140 block of SvgfTemporal.comp");

		// Must match the push_constant blocks of SvgfVariance.comp and SvgfAtrous.comp.
		struct VarianceParams { float NPhi, PPhi; };
		struct AtrousParams {
			int StepSize;
			float CPhi, NPhi, PPhi;
			int Final;
			float Strength;
			int DebugView;
			int HistoryCap;
		};

		constexpr VkDescriptorType IMAGE = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
	}

	Svgf::Svgf() {
		VulkanContext& vk = VulkanContext::Get();
		m_Frame = vk.CreateBuffer(sizeof(SvgfFrame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
		                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, MemoryCategory::SceneBuffers);
		std::vector<VkDescriptorType> temporal(8, IMAGE);
		temporal.push_back(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
		m_Temporal = std::make_unique<ComputePipeline>(ShaderPath("SvgfTemporal.spv"), temporal);
		m_Variance = std::make_unique<ComputePipeline>(ShaderPath("SvgfVariance.spv"), std::vector<VkDescriptorType>(4, IMAGE),
			static_cast<uint32_t>(sizeof(VarianceParams)));
		m_Atrous = std::make_unique<ComputePipeline>(ShaderPath("SvgfAtrous.spv"), std::vector<VkDescriptorType>(6, IMAGE),
			static_cast<uint32_t>(sizeof(AtrousParams)));
	}

	// Switching denoiser mid-session frees SVGF while the frame may still use it: everything goes
	// through Defer (R6).
	Svgf::~Svgf() {
		VulkanContext& vk = VulkanContext::Get();
		GpuBuffer frame = m_Frame;
		std::vector<GpuImage> images = { m_Sample, m_Integrated[0], m_Integrated[1], m_Moments[0], m_Moments[1], m_PingA, m_PingB };
		vk.Defer([frame, images]() mutable {
			VulkanContext& vk = VulkanContext::Get();
			vk.DestroyBuffer(frame);
			for (GpuImage& image : images)
				vk.DestroyImage(image);
		});
	}

	void Svgf::Resize(uint32_t width, uint32_t height) {
		if (m_Sample.Width == width && m_Sample.Height == height)
			return;

		// sampled: the tonemap reads the output with a sampler; transfer: PT_HDR_SOURCE=display reads it back
		const VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		VulkanContext& vk = VulkanContext::Get();
		for (GpuImage* image : { &m_Sample, &m_Integrated[0], &m_Integrated[1], &m_Moments[0], &m_Moments[1], &m_PingA, &m_PingB }) {
			GpuImage old = *image;
			vk.Defer([old]() mutable { VulkanContext::Get().DestroyImage(old); });
			*image = vk.CreateImage(VK_FORMAT_R32G32B32A32_SFLOAT, width, height, usage, MemoryCategory::RenderTargets);
			vk.TransitionToGeneral(*image);
		}
		m_HasState = false;
	}

	const GpuImage& Svgf::Run(VkCommandBuffer cmd, const SvgfInputs& in, const RenderView& view, const glm::mat4& prevViewProjection,
	                          const glm::vec3& prevCameraPosition, bool cameraMoved, bool hasHistory, bool integrate, const SvgfParams& params) {
		// Paused before anything was integrated (SVGF chosen during the pause): nothing to filter
		if (!integrate && !m_HasState)
			return in.Beauty;

		const uint32_t groupsX = (m_Sample.Width + 7) / 8, groupsY = (m_Sample.Height + 7) / 8;
		const int prev = m_Last, cur = integrate ? 1 - m_Last : m_Last;

		if (integrate) {
			GpuScope scope(cmd, "Temporal");
			SvgfFrame frame{};
			frame.InverseProjection = view.InverseProjection;
			frame.InverseView = view.InverseView;
			frame.PrevViewProjection = prevViewProjection;
			frame.CameraPosition = view.Position;
			frame.PrevCameraPosition = prevCameraPosition;
			frame.HasHistory = hasHistory && m_HasState ? 1 : 0;
			frame.CameraMoved = cameraMoved ? 1 : 0;
			frame.Alpha = params.Alpha;
			memcpy(m_Frame.Mapped, &frame, sizeof(frame));

			m_Temporal->Bind(cmd);
			m_Temporal->Image(0, m_Sample).Image(1, in.Albedo).Image(2, in.NormalDepth).Image(3, in.NormalDepthPrev)
				.Image(4, m_Integrated[prev]).Image(5, m_Moments[prev]).Image(6, m_Integrated[cur]).Image(7, m_Moments[cur]).Buffer(8, m_Frame).Commit(cmd);
			vkCmdDispatch(cmd, groupsX, groupsY, 1);
			ComputeBarrier(cmd);
			m_Last = cur;
			m_HasState = true;
		}

		{
			GpuScope scope(cmd, "Variance");
			m_Variance->Bind(cmd);
			m_Variance->Image(0, m_Integrated[cur]).Image(1, m_Moments[cur]).Image(2, in.NormalDepth).Image(3, m_PingA).Commit(cmd);
			const VarianceParams variance{ params.NPhi, params.PPhi };
			m_Variance->PushConstants(cmd, &variance, sizeof(variance));
			vkCmdDispatch(cmd, groupsX, groupsY, 1);
			ComputeBarrier(cmd);
		}

		// Ping-pong from the variance pass's PingA: outputs B, A, B, A, B -> final in PingB. Nothing goes
		// back into the SVGF History: a filtered History would blur itself frame after frame (ADR 0029).
		static const char* const PASS_NAMES[5] = { "Pass 1 \xc2\xb7 step 1", "Pass 2 \xc2\xb7 step 2", "Pass 3 \xc2\xb7 step 4", "Pass 4 \xc2\xb7 step 8", "Pass 5 \xc2\xb7 step 16" };
		const GpuImage* chain[6] = { &m_PingA, &m_PingB, &m_PingA, &m_PingB, &m_PingA, &m_PingB };
		AtrousParams atrous{ 0, params.CPhi, params.NPhi, params.PPhi, 0, params.Strength, params.DebugView, params.HistoryCap };
		m_Atrous->Bind(cmd);
		for (int i = 0; i < 5; i++) {
			GpuScope scope(cmd, PASS_NAMES[i]);
			m_Atrous->Image(0, *chain[i]).Image(1, *chain[i + 1]).Image(2, in.Albedo).Image(3, in.NormalDepth)
				.Image(4, in.Beauty).Image(5, m_Moments[cur]).Commit(cmd);
			atrous.StepSize = 1 << i;
			atrous.Final = i == 4 ? 1 : 0;
			m_Atrous->PushConstants(cmd, &atrous, sizeof(atrous));
			vkCmdDispatch(cmd, groupsX, groupsY, 1);
			ComputeBarrier(cmd);
		}
		return m_PingB;
	}
}

#pragma once

#include "ptpch.h"
#include "Vulkan/ComputePipeline.h"
#include "Render/RenderView.h"

namespace Lucerna {

	// What SVGF reads from the frame: the AOVs of the path tracer and its beauty, for the blend.
	struct SvgfInputs {
		const GpuImage& Albedo;          // rgb = albedo, a = history trust
		const GpuImage& NormalDepth;     // of the frame being filtered
		const GpuImage& NormalDepthPrev; // of the previous frame: validates the reprojection
		const GpuImage& Beauty;
	};

	struct SvgfParams {
		float Strength, CPhi, NPhi, PPhi, Alpha;
		int DebugView; // 0 = denoised beauty, 5 = variance, 6 = SVGF History length
		int HistoryCap; // the scale of the History length view, as the Accumulation's view 4
	};

	// SVGF (Schied 2017) with its own History, separate from the Accumulation (ADR 0029). The path
	// tracer writes the Frame sample into Sample(); Run integrates it into the SVGF History, estimates
	// the Variance and filters with 5 à-trous iterations. The History keeps the integrated color, not
	// the filtered one: no feedback, so it converges to the reference.
	class Svgf {
	public:
		Svgf();
		~Svgf();

		// (Re)allocates at the render resolution; a new size drops the History. No-op if unchanged.
		void Resize(uint32_t width, uint32_t height);
		const GpuImage& Sample() const { return m_Sample; }

		// integrate = false (pause): no new sample, the saved History is filtered again and gives the
		// same image. hasHistory = false drops the History (reset of the Accumulation, F1).
		// Returns the image for the tonemap.
		const GpuImage& Run(VkCommandBuffer cmd, const SvgfInputs& in, const RenderView& view, const glm::mat4& prevViewProjection,
		                    const glm::vec3& prevCameraPosition, bool cameraMoved, bool hasHistory, bool integrate, const SvgfParams& params);
	private:
		std::unique_ptr<ComputePipeline> m_Temporal, m_Variance, m_Atrous;
		GpuBuffer m_Frame; // camera of this frame and of the previous one, for the reprojection

		GpuImage m_Sample;      // Frame sample: irradiance rgb, luminance² in a
		GpuImage m_Integrated[2]; // SVGF History: integrated color rgb (ping-pong)
		GpuImage m_Moments[2];    // SVGF History: mu1, mu2, N (ping-pong)
		GpuImage m_PingA, m_PingB;
		int m_Last = 0;           // the index of m_Integrated/m_Moments written by the last integration
		bool m_HasState = false; // something was integrated since the last Resize
	};
}

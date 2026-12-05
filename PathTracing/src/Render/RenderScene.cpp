#include "Render/RenderScene.h"
#include "Core/AliasTable.h"
#include "Core/Profiler.h"

#include "stb/stb_image.h"
#include <cstring>

namespace Lucerna {

	namespace {
		// Gli emettitori per la NEE: sfere e quad con materiale emissivo, il Sole, le luci punto e
		// spot. Le istanze di mesh emissive si aggiungono in BuildLights (ADR 0025).
		std::vector<GPULight> CollectLights(const Scene& scene, const AssetLibrary& assets, const std::unordered_map<ObjectId, int>& materialIndex) {
			std::vector<GPULight> lights;

			auto radianceOf = [&](const ObjectId& id, glm::vec3& outRadiance) -> bool {
				const auto found = materialIndex.find(id);
				if (found == materialIndex.end())
					return false;
				const Material& m = assets.Materials()[found->second];
				glm::vec3 rad = glm::vec3(m.EmissiveColor) * m.EmissiveStrenght;
				// luminanza Rec.709: scarta gli emissivi neri o a strength nulla
				float lum = glm::dot(rad, glm::vec3(0.2126f, 0.7152f, 0.0722f));
				if (lum <= 1e-4f)
					return false;
				outRadiance = rad;
				return true;
			};

			// Sfere emissive: campionate via cono (solid angle). Meta = (tipo=0, objType=0, indice).
			for (size_t i = 0; i < scene.Spheres().size(); i++) {
				glm::vec3 rad;
				if (!radianceOf(scene.Spheres()[i].Material, rad))
					continue;
				float r = scene.Spheres()[i].Position.w;
				GPULight L;
				L.Emission = glm::vec4(rad, 4.0f * 3.14159265f * r * r); // area (non usata dal cono)
				L.P = glm::vec4(glm::vec3(scene.Spheres()[i].Position), r);
				L.Meta = glm::ivec4(0, 0, static_cast<int>(i), 0);
				lights.push_back(L);
			}

			// Quad emissivi: campionati per area. Nel formato dello shader gli spigoli FISICI sono
			// E1 = U*(Width/k), E2 = V*(Height/k) con k = |U x V|, e area = Width*Height/k. Cosi'
			// il campionamento nello shader e' q = LLC + s*E1 + t*E2 con s,t in [0,1].
			for (size_t i = 0; i < scene.Quads().size(); i++) {
				glm::vec3 rad;
				if (!radianceOf(scene.Quads()[i].Material, rad))
					continue;
				glm::vec3 u = glm::vec3(scene.Quads()[i].U);
				glm::vec3 v = glm::vec3(scene.Quads()[i].V);
				glm::vec3 cr = glm::cross(u, v);
				float k = glm::length(cr);
				if (k < 1e-8f)
					continue; // quad degenere
				glm::vec3 n = cr / k;
				glm::vec3 e1 = u * (scene.Quads()[i].Width / k);
				glm::vec3 e2 = v * (scene.Quads()[i].Height / k);
				float area = (scene.Quads()[i].Width * scene.Quads()[i].Height) / k;
				GPULight L;
				L.Emission = glm::vec4(rad, area);
				L.P = glm::vec4(glm::vec3(scene.Quads()[i].PositionLLC), 0.0f);
				L.U = glm::vec4(e1, 0.0f);
				L.V = glm::vec4(e2, 0.0f);
				L.Normal = glm::vec4(n, 0.0f);
				L.Meta = glm::ivec4(1, 1, static_cast<int>(i), 0);
				lights.push_back(L);
			}

			// Il Sole: P = direzione verso la luce + cos(raggio angolare), Emission.a = angolo solido
			// del disco. Meta.y = -1: nessun oggetto in scena lo rappresenta.
			if (scene.Sun().Enabled) {
				const glm::vec3 rad = scene.Sun().Radiance();
				if (glm::dot(rad, glm::vec3(0.2126f, 0.7152f, 0.0722f)) > 1e-4f) {
					GPULight L;
					L.Emission = glm::vec4(rad, scene.Sun().SolidAngle());
					L.P = glm::vec4(scene.Sun().Direction(), scene.Sun().CosMax());
					L.Meta = glm::ivec4(2, -1, -1, 0);
					lights.push_back(L);
				}
			}

			// Luci punto e spot: Emission.rgb = intensita', P = posizione, U = direzione dello spot
			// con cos(OuterAngle) in w, V.x = cos(InnerAngle). Nessun oggetto le rappresenta.
			for (const PunctualLight& p : scene.PunctualLights()) {
				const glm::vec3 intensity = p.Color * p.Intensity;
				if (glm::dot(intensity, glm::vec3(0.2126f, 0.7152f, 0.0722f)) <= 1e-6f)
					continue;
				GPULight L;
				L.Emission = glm::vec4(intensity, 0.0f);
				L.P = glm::vec4(p.Position, 0.0f);
				if (p.Spot) {
					const float outer = glm::radians(glm::clamp(p.OuterAngle, 0.1f, 90.0f));
					const float inner = glm::radians(glm::clamp(p.InnerAngle, 0.0f, glm::degrees(outer)));
					L.U = glm::vec4(glm::normalize(p.Direction), std::cos(outer));
					L.V = glm::vec4(std::cos(inner), 0.0f, 0.0f, 0.0f);
				}
				L.Meta = glm::ivec4(p.Spot ? 4 : 3, -1, -1, 0);
				lights.push_back(L);
			}

			return lights;
		}

		// AABB world di tutte le primitive analitiche: prima le sfere, poi i quad.
		std::vector<AABB> PrimitiveBounds(const Scene& scene, const AssetLibrary& assets) {
			const int nSpheres = static_cast<int>(scene.Spheres().size());
			const int nQuads = static_cast<int>(scene.Quads().size());

			std::vector<AABB> boxes;
			boxes.reserve(nSpheres + nQuads);

			for (int i = 0; i < nSpheres; i++) {
				const glm::vec3 c = glm::vec3(scene.Spheres()[i].Position);
				const float r = scene.Spheres()[i].Position.w;
				AABB b;
				b.expand(c - glm::vec3(r));
				b.expand(c + glm::vec3(r));
				boxes.push_back(b);
			}

			for (int i = 0; i < nQuads; i++) {
				// Il quad si estende per Width/|UxV| lungo U e Height/|UxV| lungo V (vedi la
				// parametrizzazione in HitQuad): gli spigoli fisici sono quelli, non U*Width.
				const glm::vec3 u = glm::vec3(scene.Quads()[i].U);
				const glm::vec3 v = glm::vec3(scene.Quads()[i].V);
				const glm::vec3 llc = glm::vec3(scene.Quads()[i].PositionLLC);
				const float k = glm::length(glm::cross(u, v));
				AABB b;
				if (k < 1e-8f) {
					b.expand(llc); // quad degenere: AABB puntiforme, verra' comunque gonfiata sotto
				} else {
					const glm::vec3 e1 = u * (scene.Quads()[i].Width / k);
					const glm::vec3 e2 = v * (scene.Quads()[i].Height / k);
					b.expand(llc);
					b.expand(llc + e1);
					b.expand(llc + e2);
					b.expand(llc + e1 + e2);
				}
				// Un quad e' PIATTO: su un asse la AABB ha spessore zero. Un gonfiaggio minimo evita
				// i casi degeneri dello slab test con raggi paralleli a quell'asse.
				const glm::vec3 pad(1e-4f);
				b.min -= pad;
				b.max += pad;
				boxes.push_back(b);
			}

			// le istanze dei VDB (ADR 0028): la scatola della griglia portata nel mondo. Una griglia
			// che manca ha una scatola vuota, ma il suo posto: l'indice e' quello del GpuVolume.
			for (const VolumeInstance& volume : scene.Volumes()) {
				AABB b;
				const auto* grid = assets.FindGrid(volume.Grid);
				if (grid != nullptr && !grid->Data.empty()) {
					for (int corner = 0; corner < 8; corner++) {
						const glm::vec3 local((corner & 1) ? grid->BoundsMax.x : grid->BoundsMin.x,
						                      (corner & 2) ? grid->BoundsMax.y : grid->BoundsMin.y,
						                      (corner & 4) ? grid->BoundsMax.z : grid->BoundsMin.z);
						b.expand(glm::vec3(volume.Transform * glm::vec4(local, 1.0f)));
					}
				}
				else
					b = { glm::vec3(0.0f), glm::vec3(0.0f) };
				boxes.push_back(b);
			}

			return boxes;
		}

		// Il Material degli asset come lo legge lo shader: stessi campi, layer al posto degli id
		GpuMaterial ToGpu(const Material& m, const std::unordered_map<ObjectId, int>& layer) {
			auto layerOf = [&](const ObjectId& id) {
				const auto found = layer.find(id);
				return found == layer.end() ? -1.0f : static_cast<float>(found->second);
			};
			GpuMaterial g;
			g.Color = m.Color;
			g.Roughness = m.Roughness;
			g.SpecularProbability = m.SpecularProbability;
			g.RefractionRatio = m.RefractionRatio;
			g.EmissiveStrenght = m.EmissiveStrenght;
			g.EmissiveColor = m.EmissiveColor;
			g.SpecularColor = m.SpecularColor;
			g.RefractionProbability = m.RefractionProbability;
			g.RefractionRoughness = m.RefractionRoughness;
			g.RefractionColor = m.RefractionColor;
			g.AlbedoTexture = layerOf(m.AlbedoTexture);
			g.Checker = m.Checker;
			g.CheckerScale = m.CheckerScale;
			g.NoiseType = m.NoiseType;
			g.NoiseScale = m.NoiseScale;
			g.NoiseBlend = m.NoiseBlend;
			g.NoiseOctaves = m.NoiseOctaves;
			g.NoiseTurbulence = m.NoiseTurbulence;
			g.NoiseColorA = m.NoiseColorA;
			g.NoiseColorB = m.NoiseColorB;
			g.Metalness = m.Metalness;
			g.SpecularTint = m.SpecularTint;
			g.NormalTexture = layerOf(m.NormalTexture);
			g.NormalStrength = m.NormalStrength;
			g.NormalFlipY = m.NormalFlipY;
			g.AlphaTexture = layerOf(m.AlphaTexture);
			g.AlphaCutoff = m.AlphaCutoff;
			g.RoughnessTexture = layerOf(m.RoughnessTexture);
			g.MetallicTexture = layerOf(m.MetallicTexture);
			g.EmissiveTexture = layerOf(m.EmissiveTexture);
			g.VolumeDensity = m.VolumeDensity;
			g.VolumeAnisotropy = std::clamp(m.VolumeAnisotropy, -0.99f, 0.99f);
			g.VolumeColor = m.VolumeColor;
			g.VolumeOnly = m.VolumeOnly;
			g.VolumeNoise = m.VolumeNoise;
			return g;
		}
	}

	RenderScene::RenderScene() {
		LoadEnvironment();
		// anche senza texture va creato l'array: lo shader campiona sempre
		m_AlbedoTextures.Load({}, MemoryCategory::ColorTextures);
		m_DataTextures.Load({}, MemoryCategory::DataTextures, 1024, VK_FORMAT_R8G8B8A8_UNORM);
	}

	RenderScene::~RenderScene() {
		VulkanContext& vk = VulkanContext::Get();
		for (GpuBuffer* buffer : { &m_Spheres, &m_Materials, &m_Quads, &m_Meshes, &m_Lights, &m_TriPositions, &m_TriNormals, &m_TriUVs, &m_EmissiveBuffer, &m_Volumes, &m_GridData })
			vk.DestroyBuffer(*buffer);
		vk.DestroyImage(m_Environment);
		vkDestroySampler(vk.Device(), m_EnvironmentSampler, nullptr);
	}

	void RenderScene::LoadEnvironment() {
		VulkanContext& vk = VulkanContext::Get();

		const char* faces[6] = {
			"textures/EnvironmentMap/Temple/posX.png", "textures/EnvironmentMap/Temple/negX.png",
			"textures/EnvironmentMap/Temple/posY.png", "textures/EnvironmentMap/Temple/negY.png",
			"textures/EnvironmentMap/Temple/posZ.png", "textures/EnvironmentMap/Temple/negZ.png",
		};

		std::vector<unsigned char> pixels;
		int size = 0;
		for (int i = 0; i < 6; i++) {
			int width = 0, height = 0, channels = 0;
			unsigned char* face = stbi_load(faces[i], &width, &height, &channels, 4);
			if (face == nullptr) {
				std::cout << "Failed to load " << faces[i] << ": " << stbi_failure_reason() << std::endl;
				width = height = std::max(size, 1);
				pixels.resize(static_cast<size_t>(i + 1) * width * height * 4, 0);
				continue;
			}
			size = width; // le cubemap sono sempre immagini quadrate
			pixels.insert(pixels.end(), face, face + static_cast<size_t>(width) * height * 4);
			stbi_image_free(face);
		}

		m_Environment = vk.CreateImage(VK_FORMAT_R8G8B8A8_UNORM, size, size,
		                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
		                               MemoryCategory::Environment, 6, 1, VK_IMAGE_VIEW_TYPE_CUBE);

		GpuBuffer staging = vk.CreateBuffer(pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, MemoryCategory::Staging);
		memcpy(staging.Mapped, pixels.data(), pixels.size());

		const VkImage image = m_Environment.Image;
		vk.Immediate([&](VkCommandBuffer cmd) {
			auto barrier = [&](VkImageLayout from, VkImageLayout to) {
				VkImageMemoryBarrier2 b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
				b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
				b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
				b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
				b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
				b.oldLayout = from;
				b.newLayout = to;
				b.image = image;
				b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6 };
				VkDependencyInfo dependency{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
				dependency.imageMemoryBarrierCount = 1;
				dependency.pImageMemoryBarriers = &b;
				vkCmdPipelineBarrier2(cmd, &dependency);
			};
			barrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
			VkBufferImageCopy copy{};
			copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6 };
			copy.imageExtent = { static_cast<uint32_t>(size), static_cast<uint32_t>(size), 1 };
			vkCmdCopyBufferToImage(cmd, staging.Buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
			barrier(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		});
		vk.DestroyBuffer(staging);

		VkSamplerCreateInfo samplerInfo{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		vkCreateSampler(vk.Device(), &samplerInfo, nullptr, &m_EnvironmentSampler);
	}

	// Un buffer vuoto non esiste in Vulkan: una collezione vuota tiene comunque un buffer minimo,
	// e lo shader ne conosce la dimensione vera dai contatori in FrameParams.
	std::vector<MeshAccelRow> RenderScene::MeshAccel() const {
		const AccelStats& stats = m_Accel.Stats();
		std::vector<MeshAccelRow> rows;
		for (size_t i = 0; i < m_AssetRanges.size() && i < stats.Meshes.size(); i++) {
			MeshAccelRow row;
			row.Name = m_AssetNames[i];
			row.Instances = static_cast<int>(std::count(m_InstanceBlas.begin(), m_InstanceBlas.end(), static_cast<int>(i)));
			row.Opaque = static_cast<uint32_t>(m_AssetRanges[i].NumOpaque);
			row.Masked = static_cast<uint32_t>(m_AssetRanges[i].NumTriangles) - row.Opaque;
			row.Size = stats.Meshes[i].Size;
			row.Scratch = stats.Meshes[i].Scratch;
			rows.push_back(std::move(row));
		}
		return rows;
	}

	void RenderScene::Upload(GpuBuffer& buffer, const void* data, size_t bytes, MemoryCategory category) {
		VulkanContext& vk = VulkanContext::Get();
		// anche piu' del doppio del necessario rialloca: una scena piccola dopo una grande (issue #34)
		const VkDeviceSize needed = std::max<size_t>(bytes, 16);
		if (buffer.Size < needed || buffer.Size > std::max<VkDeviceSize>(needed * 2, 1 << 20)) {
			vk.DestroyBuffer(buffer);
			buffer = vk.CreateBuffer(std::max<size_t>(bytes, 16),
			                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT
			                         | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
			                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, category);
		}
		if (bytes > 0)
			vk.UploadBuffer(buffer, data, bytes);
	}

	float RenderScene::MaterialIndexOf(const ObjectId& id) const {
		const auto found = m_MaterialIndex.find(id);
		return found == m_MaterialIndex.end() ? -1.0f : static_cast<float>(found->second);
	}

	void RenderScene::Sync(const Scene& scene, const AssetLibrary& assets, uint32_t changes) {
		// Prima gli indici: tutto il resto traduce gli id in posizioni nei buffer. I materiali si
		// aggiungono solo in coda, quindi gli indici gia' caricati restano validi.
		// Un materiale modificato ricarica solo i materiali; uno nuovo cambia anche gli indici
		// che primitive e mesh portano sulla GPU.
		bool materialsAdded = false;
		if (changes & MaterialsChanged) {
			materialsAdded = assets.Materials().size() != m_MaterialIndex.size();
			for (size_t i = 0; i < assets.Materials().size() && !materialsAdded; i++) {
				const auto found = m_MaterialIndex.find(assets.Materials()[i].Id);
				materialsAdded = found == m_MaterialIndex.end() || found->second != static_cast<int>(i);
			}
		}
		if (materialsAdded) {
			m_MaterialIndex.clear();
			for (size_t i = 0; i < assets.Materials().size(); i++)
				m_MaterialIndex[assets.Materials()[i].Id] = static_cast<int>(i);
		}

		// I layer sono un dettaglio della GPU (issue #26): ogni tipo di texture ha il suo array, e
		// una texture tolta libera il suo. Il decode e' costoso: si ricarica solo se l'elenco cambia.
		if (changes & TexturesChanged) {
			std::vector<std::string> color, data;
			m_TextureLayer.clear();
			for (const auto& texture : assets.Textures()) {
				std::vector<std::string>& list = texture.Kind == TextureKind::Color ? color : data;
				m_TextureLayer[texture.Id] = static_cast<int>(list.size());
				list.push_back(texture.Path);
			}
			{
				PROFILE_SCOPE("Color textures");
				m_AlbedoTextures.Load(color, MemoryCategory::ColorTextures);
			}
			PROFILE_SCOPE("Data textures");
			m_DataTextures.Load(data, MemoryCategory::DataTextures, 1024, VK_FORMAT_R8G8B8A8_UNORM);
		}

		if (changes & (GeometryChanged | InstancesChanged)) {
			PROFILE_SCOPE("Triangle buffers");
			BuildGeometry(scene, assets);
		}
		if ((changes & (GeometryChanged | InstancesChanged | MeshesChanged)) || materialsAdded) {
			PROFILE_SCOPE("Mesh infos");
			BuildMeshInfos(scene, assets);
		}
		if (changes & (GeometryChanged | InstancesChanged)) {
			PROFILE_SCOPE("BLAS build");
			m_Accel.BuildMeshes(m_AssetRanges, m_TriPositions);
		}

		if ((changes & PrimitivesChanged) || materialsAdded) {
			std::vector<GpuSphere> spheres;
			for (const Sphere& s : scene.Spheres())
				spheres.push_back({ s.Position, MaterialIndexOf(s.Material) });
			std::vector<GpuQuad> quads;
			for (const Quad& q : scene.Quads())
				quads.push_back({ q.PositionLLC, q.U, q.V, MaterialIndexOf(q.Material), q.Width, q.Height });
			Upload(m_Spheres, spheres.data(), sizeof(GpuSphere) * spheres.size());
			Upload(m_Quads, quads.data(), sizeof(GpuQuad) * quads.size());
			m_NumSpheres = static_cast<int>(spheres.size());
			m_NumQuads = static_cast<int>(quads.size());
		}
		if (changes & GridsChanged)
			m_GridsDirty = true;
		if ((changes & (VolumesChanged | GridsChanged)) || materialsAdded) {
			PROFILE_SCOPE("Volumes");
			BuildVolumes(scene, assets);
		}
		if (changes & (PrimitivesChanged | VolumesChanged | GridsChanged)) {
			PROFILE_SCOPE("Primitive BLAS build");
			m_Accel.BuildPrimitives(PrimitiveBounds(scene, assets));
		}
		if (changes & (GeometryChanged | InstancesChanged | MeshesChanged | PrimitivesChanged | VolumesChanged | GridsChanged)) {
			PROFILE_SCOPE("TLAS build");
			m_Accel.BuildTopLevel(m_MeshInfos, m_InstanceBlas);
		}

		if (changes & (MaterialsChanged | TexturesChanged)) {
			std::vector<GpuMaterial> materials;
			m_HasVolumes = false;
			for (const Material& m : assets.Materials()) {
				materials.push_back(ToGpu(m, m_TextureLayer));
				m_HasVolumes |= m.VolumeOnly > 0.5f || m.VolumeDensity > 0.0f;
			}
			Upload(m_Materials, materials.data(), sizeof(GpuMaterial) * materials.size());
			m_NumMaterials = static_cast<int>(materials.size());
		}

		// La light list dipende dalle primitive emissive, dai materiali, dal Sole e dalle luci, e dalle
		// istanze di mesh: le emissive sono voci della lista, e il MeshInfo ne porta l'indice
		if (changes & MaterialsChanged)
			m_EmissiveDirty = true; // un'emissione cambiata cambia i pesi dei triangoli
		if ((changes & (PrimitivesChanged | MaterialsChanged | LightsChanged | GeometryChanged | InstancesChanged | MeshesChanged)) || materialsAdded) {
			PROFILE_SCOPE("Light list");
			BuildLights(scene, assets);
		}

		if (changes & EnvironmentChanged) {
			m_BackgroundColor = scene.BackgroundColor();
			m_EnvironmentMapping = scene.EnvironmentMapping();
		}
	}

	// I triangoli degli asset usati da almeno un'istanza, uno dopo l'altro, e un BLAS per asset:
	// due istanze dello stesso asset dividono entrambi (issue #26). Dentro ogni asset i triangoli
	// mascherati vanno in coda e diventano la seconda geometria del BLAS, l'unica non opaca
	// (ADR 0008). Lo slot di un triangolo diventa l'indice del suo materiale nel buffer.
	void RenderScene::BuildGeometry(const Scene& scene, const AssetLibrary& assets) {
		// ponytail: un asset ha una sola partizione, calcolata col materiale della prima istanza per
		// i triangoli senza slot; un'istanza con un materiale mascherato diverso resta opaca.
		// Servirebbe un BLAS per (asset, partizione).
		std::unordered_map<ObjectId, ObjectId> fallback;
		for (const Mesh& mesh : scene.Meshes())
			fallback.emplace(mesh.Asset, mesh.Material);

		std::vector<TrianglePosition> positions;
		std::vector<TriangleNormal> normals;
		std::vector<TriangleUV> uvs;
		m_TriangleArea.clear();
		m_TriangleMaterial.clear();
		m_EmissiveDirty = true;
		m_AssetRanges.clear();
		m_AssetNames.clear();
		m_AssetBlas.clear();
		for (const auto& asset : assets.Meshes()) {
			const auto used = fallback.find(asset.Id);
			if (used == fallback.end() || asset.Triangles.empty())
				continue;

			auto materialOf = [&](const Triangle& t) -> float {
				const int slot = static_cast<int>(t.MaterialSlot);
				if (slot < 0 || slot >= static_cast<int>(asset.MaterialSlots.size()))
					return -1.0f; // il materiale dell'istanza
				return MaterialIndexOf(asset.MaterialSlots[slot]);
			};
			auto masked = [&](const Triangle& t) {
				const float own = materialOf(t);
				const int mi = static_cast<int>(own >= 0.0f ? own : MaterialIndexOf(used->second));
				return mi >= 0 && mi < static_cast<int>(assets.Materials().size()) && assets.Materials()[mi].AlphaCutoff > 0.0f;
			};

			std::vector<uint32_t> order(asset.Triangles.size());
			for (uint32_t i = 0; i < order.size(); i++)
				order[i] = i;
			const auto opaqueEnd = std::stable_partition(order.begin(), order.end(),
				[&](uint32_t t) { return !masked(asset.Triangles[t]); });

			MeshInfo range;
			range.FirstTriangle = static_cast<float>(positions.size());
			range.NumTriangles = static_cast<float>(order.size());
			range.NumOpaque = static_cast<float>(opaqueEnd - order.begin());
			m_AssetBlas[asset.Id] = static_cast<int>(m_AssetRanges.size());
			m_AssetRanges.push_back(range);
			m_AssetNames.push_back(asset.Name);

			for (uint32_t i : order) {
				const Triangle& t = asset.Triangles[i];
				positions.push_back({ t.A, t.B, t.C });
				normals.push_back({ t.NormalA, t.NormalB, t.NormalC });
				// A.z porta il materiale del triangolo (-1 = quello dell'istanza); B/C restano liberi
				const float material = materialOf(t);
				uvs.push_back({ glm::vec4(t.UVA, material, 0.0f), glm::vec4(t.UVB, 0.0f, 0.0f), glm::vec4(t.UVC, 0.0f, 0.0f) });
				m_TriangleArea.push_back(0.5f * glm::length(glm::cross(glm::vec3(t.B - t.A), glm::vec3(t.C - t.A))));
				m_TriangleMaterial.push_back(static_cast<int>(material));
			}
		}
		Upload(m_TriPositions, positions.data(), sizeof(TrianglePosition) * positions.size(), MemoryCategory::TriangleBuffers);
		Upload(m_TriNormals, normals.data(), sizeof(TriangleNormal) * normals.size(), MemoryCategory::TriangleBuffers);
		Upload(m_TriUVs, uvs.data(), sizeof(TriangleUV) * uvs.size(), MemoryCategory::TriangleBuffers);
	}

	void RenderScene::BuildMeshInfos(const Scene& scene, const AssetLibrary& assets) {
		m_MeshInfos.clear();
		m_InstanceBlas.clear();
		for (const Mesh& mesh : scene.Meshes()) {
			const MeshAsset* asset = assets.FindMesh(mesh.Asset);
			const auto blas = m_AssetBlas.find(mesh.Asset);
			MeshInfo info;
			if (asset != nullptr && blas != m_AssetBlas.end()) {
				const AABB bounds = WorldBounds(mesh, assets);
				info = m_AssetRanges[blas->second];
				info.BoundsMin = glm::vec4(bounds.min, 0.0f);
				info.BoundsMax = glm::vec4(bounds.max, 0.0f);
				info.LocalMin = asset->LocalMin;
				info.LocalMax = asset->LocalMax;
			}
			info.Transform = mesh.Transform;
			info.InvTransform = glm::inverse(mesh.Transform);
			info.MaterialIndex = MaterialIndexOf(mesh.Material);
			m_MeshInfos.push_back(info);
			m_InstanceBlas.push_back(blas != m_AssetBlas.end() ? blas->second : -1);
		}
		Upload(m_Meshes, m_MeshInfos.data(), sizeof(MeshInfo) * m_MeshInfos.size());
	}

	// La NEE sceglie la voce in proporzione alla sua potenza (ADR 0026): la luminanza del flusso
	// emesso, con la stessa alias table dei triangoli emissivi. Il Sole consegna alla scena la
	// sua irradianza sul disco che la contiene; le mesh portano in world il totale delle loro
	// aree locali con |det|^(2/3). Probabilita' e casella finiscono nella voce, cosi' NEE e MIS
	// leggono lo stesso numero.
	void RenderScene::PickByPower(std::vector<GPULight>& lights, const Scene& scene, const AssetLibrary& assets) const {
		if (lights.empty())
			return;
		const glm::vec3 lum709(0.2126f, 0.7152f, 0.0722f);
		constexpr float pi = 3.14159265f;

		// la sfera che contiene la scena, solo se c'e' il Sole a chiederla
		float sceneRadius = 0.0f;
		if (std::any_of(lights.begin(), lights.end(), [](const GPULight& L) { return L.Meta.x == 2; })) {
			AABB box;
			for (const AABB& b : PrimitiveBounds(scene, assets)) {
				box.expand(b.min);
				box.expand(b.max);
			}
			for (const MeshInfo& info : m_MeshInfos)
				if (info.NumTriangles > 0.0f) {
					box.expand(glm::vec3(info.BoundsMin));
					box.expand(glm::vec3(info.BoundsMax));
				}
			for (const PunctualLight& p : scene.PunctualLights())
				box.expand(p.Position);
			if (box.min.x <= box.max.x)
				sceneRadius = 0.5f * glm::length(box.max - box.min);
		}

		std::vector<float> power(lights.size());
		for (size_t i = 0; i < lights.size(); i++) {
			const GPULight& L = lights[i];
			const float lum = glm::dot(glm::vec3(L.Emission), lum709);
			switch (L.Meta.x) {
			case 0: power[i] = pi * L.Emission.a * lum; break;        // sfera, solo verso fuori
			case 1: power[i] = 2.0f * pi * L.Emission.a * lum; break; // quad, due lati
			case 2: power[i] = lum * L.Emission.a * pi * sceneRadius * sceneRadius; break; // Sole: E * pi r^2
			case 3: power[i] = 4.0f * pi * lum; break;
			case 4: power[i] = 2.0f * pi * lum * (1.0f - 0.5f * (L.V.x + L.U.w)); break;
			case 5: {
				// Emission.a e' il totale di area locale per luminanza: con |det|^(2/3) diventa world
				const float det = std::abs(glm::determinant(glm::mat3(m_MeshInfos[L.Meta.z].Transform)));
				power[i] = 2.0f * pi * L.Emission.a * std::pow(det, 2.0f / 3.0f);
				break;
			}
			}
		}
		std::vector<AliasEntry> table = BuildAliasTable(power);
		double total = 0.0;
		for (float p : power)
			total += std::max(p, 0.0f);
		if (table.empty()) {
			// nessuna potenza misurabile (un Sole in una scena vuota): si torna all'uniforme
			std::fill(power.begin(), power.end(), 1.0f);
			table = BuildAliasTable(power);
			total = static_cast<double>(power.size());
		}
		for (size_t i = 0; i < lights.size(); i++)
			lights[i].Pick = glm::vec4(static_cast<float>(std::max(power[i], 0.0f) / total), table[i].Prob, static_cast<float>(table[i].Alias), 0.0f);
	}

	// Le griglie VDB e le loro istanze (ADR 0028). Le griglie stanno una dopo l'altra in un buffer,
	// ognuna a un offset multiplo di 32 byte come vuole NanoVDB; si ricaricano solo se cambiano.
	void RenderScene::BuildVolumes(const Scene& scene, const AssetLibrary& assets) {
		if (m_GridsDirty) {
			std::vector<uint32_t> data;
			m_GridOffset.clear();
			for (const auto& grid : assets.Grids()) {
				if (grid.Data.empty())
					continue;
				data.resize((data.size() + 7) / 8 * 8, 0u);
				m_GridOffset[grid.Id] = static_cast<uint32_t>(data.size() * 4);
				data.insert(data.end(), grid.Data.begin(), grid.Data.end());
			}
			Upload(m_GridData, data.data(), data.size() * 4, MemoryCategory::SceneBuffers);
			m_GridsDirty = false;
		}

		std::vector<GpuVolume> volumes;
		for (const VolumeInstance& instance : scene.Volumes()) {
			GpuVolume v;
			v.Transform = instance.Transform;
			v.InvTransform = glm::inverse(instance.Transform);
			v.Material = MaterialIndexOf(instance.Material);
			const auto* grid = assets.FindGrid(instance.Grid);
			const auto offset = m_GridOffset.find(instance.Grid);
			if (grid != nullptr && offset != m_GridOffset.end()) {
				v.BoundsMin = glm::vec4(grid->BoundsMin, 0.0f);
				v.BoundsMax = glm::vec4(grid->BoundsMax, 0.0f);
				v.GridOffset = offset->second;
				v.MaxValue = grid->MaxValue;
			}
			volumes.push_back(v);
		}
		Upload(m_Volumes, volumes.data(), sizeof(GpuVolume) * volumes.size());
		m_NumVolumes = static_cast<int>(volumes.size());
	}

	void RenderScene::BuildLights(const Scene& scene, const AssetLibrary& assets) {
		std::vector<GPULight> lights = CollectLights(scene, assets, m_MaterialIndex);

		// Le istanze di mesh con triangoli emissivi (ADR 0025): una voce ciascuna, che sceglie il
		// triangolo con la alias table del suo (asset, materiale dell'istanza). Il peso di un
		// triangolo e' area locale per luminanza dell'emissione: EmissiveWeight nello shader lo
		// ricalcola uguale, per la pdf della NEE e per la MIS.
		const int numMaterials = static_cast<int>(assets.Materials().size());
		std::vector<float> luminance(numMaterials, 0.0f);
		for (int i = 0; i < numMaterials; i++) {
			const Material& m = assets.Materials()[i];
			const float lum = glm::dot(glm::vec3(m.EmissiveColor) * m.EmissiveStrenght, glm::vec3(0.2126f, 0.7152f, 0.0722f));
			luminance[i] = lum > 1e-4f ? lum : 0.0f;
		}
		if (m_EmissiveDirty) {
			m_EmissiveTables.clear();
			m_EmissiveSamples.clear();
		}
		bool tablesGrew = m_EmissiveDirty;
		for (size_t i = 0; i < m_MeshInfos.size(); i++) {
			MeshInfo& info = m_MeshInfos[i];
			info.Emitter = glm::vec4(-1.0f, 0.0f, 0.0f, 0.0f);
			const int range = i < m_InstanceBlas.size() ? m_InstanceBlas[i] : -1;
			if (range < 0 || numMaterials == 0)
				continue;
			// come HandleHit: un triangolo senza materiale suo prende quello dell'istanza, clampato
			const int instanceMaterial = glm::clamp(static_cast<int>(info.MaterialIndex), 0, numMaterials - 1);
			const auto key = std::make_pair(range, instanceMaterial);
			auto found = m_EmissiveTables.find(key);
			if (found == m_EmissiveTables.end()) {
				PROFILE_SCOPE("Emissive triangle table");
				const uint32_t first = static_cast<uint32_t>(m_AssetRanges[range].FirstTriangle);
				const uint32_t count = static_cast<uint32_t>(m_AssetRanges[range].NumTriangles);
				std::vector<float> weights;
				std::vector<int> triangles;
				double total = 0.0;
				for (uint32_t t = first; t < first + count && t < m_TriangleArea.size(); t++) {
					const int material = m_TriangleMaterial[t] >= 0 ? glm::clamp(m_TriangleMaterial[t], 0, numMaterials - 1) : instanceMaterial;
					const float weight = m_TriangleArea[t] * luminance[material];
					if (weight <= 0.0f)
						continue;
					weights.push_back(weight);
					triangles.push_back(static_cast<int>(t));
					total += weight;
				}
				EmissiveTable table;
				if (!weights.empty()) {
					table = { static_cast<uint32_t>(m_EmissiveSamples.size()), static_cast<uint32_t>(weights.size()), static_cast<float>(total) };
					for (const AliasEntry& entry : BuildAliasTable(weights)) {
						const size_t k = m_EmissiveSamples.size() - table.Offset;
						m_EmissiveSamples.push_back({ entry.Prob, triangles[k], triangles[entry.Alias], 0.0f });
					}
					tablesGrew = true;
				}
				found = m_EmissiveTables.emplace(key, table).first;
			}
			const EmissiveTable& table = found->second;
			if (table.Count == 0)
				continue;
			GPULight L;
			L.Emission = glm::vec4(1.0f, 1.0f, 1.0f, table.Total); // la radianza viene dal materiale del triangolo
			L.U = glm::vec4(static_cast<float>(table.Count), 0.0f, 0.0f, 0.0f);
			L.Meta = glm::ivec4(5, 2, static_cast<int>(i), static_cast<int>(table.Offset));
			info.Emitter.x = static_cast<float>(lights.size());
			lights.push_back(L);
		}
		m_EmissiveDirty = false;
		PickByPower(lights, scene, assets);
		if (tablesGrew)
			Upload(m_EmissiveBuffer, m_EmissiveSamples.data(), sizeof(GpuEmissiveSample) * m_EmissiveSamples.size());
		Upload(m_Meshes, m_MeshInfos.data(), sizeof(MeshInfo) * m_MeshInfos.size());

		m_NumLights = static_cast<int>(lights.size());
		if (getenv("PT_LIGHTS"))
			std::cout << "PTLIGHTS " << m_NumLights << " spheres=" << scene.Spheres().size()
			          << " quads=" << scene.Quads().size() << " emissive triangles=" << m_EmissiveSamples.size() << std::endl;
		Upload(m_Lights, lights.data(), sizeof(GPULight) * lights.size());

		m_SunDirection = m_SunRadiance = glm::vec4(0.0f);
		m_SunPick = 0.0f;
		for (const GPULight& L : lights)
			if (L.Meta.x == 2)
				m_SunPick = L.Pick.x;
		if (scene.Sun().Enabled) {
			m_SunDirection = glm::vec4(scene.Sun().Direction(), scene.Sun().CosMax());
			m_SunRadiance = glm::vec4(scene.Sun().Radiance(), scene.Sun().SolidAngle());
		}
	}
}

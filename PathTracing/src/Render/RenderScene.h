#pragma once

#include <map>

#ifndef RENDER_RENDERSCENE_H
#define RENDER_RENDERSCENE_H

#include "ptpch.h"
#include "Scene/Scene.h"
#include "Render/GpuTypes.h"
#include "Render/SceneAccel.h"
#include "Vulkan/TextureArray.h"

namespace Lucerna {

	/*
	* La scena come la consuma la GPU (issue #24): buffer di triangoli, materiali, primitive e
	* mesh, light list, strutture di accelerazione, texture array e cubemap dell'ambiente.
	* Si costruisce dalla Scene e dalla AssetLibrary ed e' l'unica cosa che il path tracer legge;
	* scena e asset non contengono niente di questa forma. E' la divisione descrizione/rappresentazione di Hydra o dell'FScene
	* di Unreal.
	*
	* Si aggiorna solo cio' che scena e asset segnalano come cambiato (issue #25): spostare una mesh
	* rifa' la TLAS, un materiale ricarica i materiali e la light list, e triangoli e BLAS (decine
	* di MB su Sponza) si toccano solo quando cambia la geometria.
	*/
	// Un asset di geometria come lo vede il profiler: il suo BLAS e quante istanze lo usano
	struct MeshAccelRow {
		std::string Name;
		int Instances = 0;
		uint32_t Opaque = 0, Masked = 0; // i triangoli delle due geometrie del BLAS (ADR 0008)
		VkDeviceSize Size = 0, Scratch = 0;
	};

	class RenderScene {
	public:
		RenderScene();
		~RenderScene();
		RenderScene(const RenderScene&) = delete;
		RenderScene& operator=(const RenderScene&) = delete;

		// Prima del frame, con i cambiamenti di scena e asset (SceneChange) dall'ultima volta.
		void Sync(const Scene& scene, const AssetLibrary& assets, uint32_t changes);

		const GpuBuffer& Spheres() const { return m_Spheres; }
		const GpuBuffer& Materials() const { return m_Materials; }
		const GpuBuffer& Quads() const { return m_Quads; }
		const GpuBuffer& Meshes() const { return m_Meshes; }
		const GpuBuffer& TriPositions() const { return m_TriPositions; }
		const GpuBuffer& TriNormals() const { return m_TriNormals; }
		const GpuBuffer& TriUVs() const { return m_TriUVs; }
		const GpuBuffer& Lights() const { return m_Lights; }
		const GpuBuffer& EmissiveSamples() const { return m_EmissiveBuffer; }
		const GpuBuffer& Volumes() const { return m_Volumes; }   // le istanze delle griglie VDB (ADR 0028)
		const GpuBuffer& GridData() const { return m_GridData; } // i buffer NanoVDB, uno dopo l'altro
		const VkAccelerationStructureKHR& TopLevel() const { return m_Accel.TopLevel(); }
		const AccelStats& Accel() const { return m_Accel.Stats(); }
		std::vector<MeshAccelRow> MeshAccel() const; // una riga per asset con un BLAS
		const TextureArray& AlbedoTextures() const { return m_AlbedoTextures; }
		const TextureArray& DataTextures() const { return m_DataTextures; }
		const GpuImage& Environment() const { return m_Environment; }
		VkSampler EnvironmentSampler() const { return m_EnvironmentSampler; }

		// Cio' che lo shader riceve in FrameParams invece che in un buffer
		int NumLights() const { return m_NumLights; }
		int NumSpheres() const { return m_NumSpheres; }
		int NumMaterials() const { return m_NumMaterials; }
		int NumQuads() const { return m_NumQuads; }
		int NumVolumes() const { return m_NumVolumes; }
		const glm::vec3& BackgroundColor() const { return m_BackgroundColor; }
		bool EnvironmentMapping() const { return m_EnvironmentMapping; }
		const glm::vec4& SunDirection() const { return m_SunDirection; } // xyz verso il Sole, w = cos del raggio
		const glm::vec4& SunRadiance() const { return m_SunRadiance; }   // rgb, w = angolo solido; zero se spento
		float SunPick() const { return m_SunPick; } // la probabilita' con cui la NEE sceglie il Sole (ADR 0026)
		bool HasVolumes() const { return m_HasVolumes || m_NumVolumes > 0; } // qualche Mezzo diffonde o e' un Confine (ADR 0028)

	private:
		void BuildGeometry(const Scene& scene, const AssetLibrary& assets);
		void BuildMeshInfos(const Scene& scene, const AssetLibrary& assets);
		void PickByPower(std::vector<GPULight>& lights, const Scene& scene, const AssetLibrary& assets) const;
		void BuildLights(const Scene& scene, const AssetLibrary& assets);
		void BuildVolumes(const Scene& scene, const AssetLibrary& assets);
		float MaterialIndexOf(const ObjectId& id) const; // -1 = nessun materiale
		void Upload(GpuBuffer& buffer, const void* data, size_t bytes, MemoryCategory category = MemoryCategory::SceneBuffers);
		void LoadEnvironment();

	private:
		GpuBuffer m_Spheres, m_Materials, m_Quads, m_Meshes, m_Lights;
		GpuBuffer m_TriPositions, m_TriNormals, m_TriUVs;
		GpuBuffer m_Volumes, m_GridData;
		std::unordered_map<ObjectId, uint32_t> m_GridOffset; // griglia -> byte nel buffer delle griglie
		SceneAccel m_Accel;

		TextureArray m_AlbedoTextures;
		TextureArray m_DataTextures;
		GpuImage m_Environment;
		VkSampler m_EnvironmentSampler = VK_NULL_HANDLE;

		// Gli id diventano posizioni nei buffer solo qui (issue #26)
		std::unordered_map<ObjectId, int> m_MaterialIndex;
		std::unordered_map<ObjectId, int> m_TextureLayer;   // layer nell'array del suo tipo
		std::unordered_map<ObjectId, int> m_AssetBlas;      // asset di geometria -> indice in m_AssetRanges
		std::vector<MeshInfo> m_AssetRanges;  // per asset usato: triangoli e partizione, il suo BLAS
		std::vector<std::string> m_AssetNames; // per asset usato, per il profiler
		// Per triangolo, nell'ordine dei buffer GPU: l'area locale e il materiale (-1 = quello
		// dell'istanza). Bastano a ricostruire le tabelle dei triangoli emissivi senza la geometria.
		std::vector<float> m_TriangleArea;
		std::vector<int> m_TriangleMaterial;
		// Le alias table dei triangoli emissivi, una per (asset, materiale dell'istanza), tutte
		// in un buffer (ADR 0025). Si rifanno quando cambiano geometria, istanze o materiali.
		struct EmissiveTable {
			uint32_t Offset = 0, Count = 0;
			float Total = 0.0f;
		};
		std::map<std::pair<int, int>, EmissiveTable> m_EmissiveTables;
		std::vector<GpuEmissiveSample> m_EmissiveSamples;
		GpuBuffer m_EmissiveBuffer;
		bool m_EmissiveDirty = true;
		std::vector<MeshInfo> m_MeshInfos;    // per istanza: l'ingresso della TLAS
		std::vector<int> m_InstanceBlas;      // per istanza: il BLAS del suo asset, -1 = nessuno

		int m_NumLights = 0, m_NumSpheres = 0, m_NumMaterials = 0, m_NumQuads = 0, m_NumVolumes = 0;
		glm::vec3 m_BackgroundColor{ 0.0f };
		bool m_EnvironmentMapping = false;
		glm::vec4 m_SunDirection{ 0.0f }, m_SunRadiance{ 0.0f };
		float m_SunPick = 0.0f;
		bool m_HasVolumes = false;
		bool m_GridsDirty = true; // griglie ricaricate (stesso id, dati nuovi): il buffer va rifatto
	};
}

#endif // RENDER_RENDERSCENE_H

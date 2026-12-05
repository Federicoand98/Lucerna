#pragma once

#ifndef ASSETS_ASSETLIBRARY_H
#define ASSETS_ASSETLIBRARY_H

#include "ptpch.h"
#include "Assets/Material.h"
#include "Core/SceneObject.h"
#include "Core/SceneChange.h"

namespace Lucerna {

	/*
	* Gli asset (issue #26): geometria delle mesh, materiali e texture, ognuno con un id. Gli
	* oggetti della scena li citano per id invece di contenerli, come oggetti e data-block in
	* Blender: lo stesso modello piazzato due volte si carica una volta e ha un solo BLAS.
	* La libreria non sa leggere nessun formato: lo fanno i loader, che le consegnano asset fatti.
	*/

	enum class TextureKind { Color, Data }; // Color = sRGB (albedo), Data = UNORM (normal map, alpha mask)

	struct Texture {
		std::string Path;
		TextureKind Kind = TextureKind::Color;
	};

	// Un triangolo in local space. MaterialSlot indicizza gli slot della sua mesh; -1 = il
	// materiale dell'istanza (mono-materiale). Per gli OBJ multi-materiale e' l'usemtl.
	struct Triangle {
		glm::vec4 A;
		glm::vec4 B;
		glm::vec4 C;
		glm::vec4 NormalA;
		glm::vec4 NormalB;
		glm::vec4 NormalC;
		glm::vec2 UVA{ 0.0f };
		glm::vec2 UVB{ 0.0f };
		glm::vec2 UVC{ 0.0f };
		float MaterialSlot = -1.0f;
	};

	// Da dove viene una geometria: un OBJ intero, o una primitive di una mesh glTF. E' anche la
	// chiave con cui la libreria riconosce un asset gia' caricato, e quello che si salva nel JSON.
	struct MeshSource {
		std::string File;
		int Mesh = -1;       // glTF: indice della mesh; -1 per un OBJ
		int Primitive = -1;  // glTF: indice della primitive nella mesh
		bool operator==(const MeshSource&) const = default;
	};

	struct MeshAsset {
		MeshSource Source;
		std::vector<Triangle> Triangles;
		glm::vec4 LocalMin{ 0.0f }; // AABB in local space
		glm::vec4 LocalMax{ 0.0f };
		std::vector<ObjectId> MaterialSlots; // i materiali che i triangoli citano per slot
	};

	// Una griglia VDB (ADR 0028): la densita' di un fumo o di una nuvola, letta da un .nvdb o da un
	// .vdb e tenuta come buffer NanoVDB, che e' gia' il formato che legge lo shader. La griglia ha
	// il suo spazio (quello del file); l'istanza Volume della scena lo porta nel mondo.
	struct GridSource {
		std::string File;
		std::string Grid; // il nome della griglia nel file ("density")
		bool operator==(const GridSource&) const = default;
	};

	struct VolumeGrid {
		GridSource Source;
		std::vector<uint32_t> Data;      // il buffer NanoVDB; non si salva, si rilegge dalla sorgente
		glm::vec3 BoundsMin{ 0.0f };     // la scatola dei voxel attivi, nello spazio della griglia
		glm::vec3 BoundsMax{ 0.0f };
		float MaxValue = 1.0f;           // il valore piu' alto: il maggiorante del delta tracking
	};

	// Le tabelle per il file di scena (ADR 0010). I triangoli non si salvano: si rileggono dalla
	// sorgente, che e' tutto cio' che serve per ritrovarli.
	constexpr auto JsonFields(const Texture*) {
		return std::make_tuple(Field("path", &Texture::Path),
			Custom<Texture>("kind", [](const Texture& t) { return std::string(t.Kind == TextureKind::Color ? "color" : "data"); },
			                        [](Texture& t, const std::string& k) { t.Kind = k == "data" ? TextureKind::Data : TextureKind::Color; }));
	}

	constexpr auto JsonFields(const MeshSource*) {
		return std::make_tuple(Field("file", &MeshSource::File), Field("mesh", &MeshSource::Mesh), Field("primitive", &MeshSource::Primitive));
	}

	constexpr auto JsonFields(const GridSource*) {
		return std::make_tuple(Field("file", &GridSource::File), Field("grid", &GridSource::Grid));
	}

	constexpr auto JsonFields(const VolumeGrid*) {
		return std::make_tuple(Field("source", &VolumeGrid::Source));
	}

	constexpr auto JsonFields(const MeshAsset*) {
		return std::make_tuple(Field("source", &MeshAsset::Source), Field("materialSlots", &MeshAsset::MaterialSlots));
	}

	// Gli asset con la loro API di modifica: come la Scene, ogni modifica registra cosa ha
	// toccato, e chi legge ha solo accesso const (issue #29).
	class AssetLibrary {
	public:
		const ObjectList<Material>& Materials() const { return m_Materials; }
		const ObjectList<Texture>& Textures() const { return m_Textures; }
		const ObjectList<MeshAsset>& Meshes() const { return m_Meshes; }
		const ObjectList<VolumeGrid>& Grids() const { return m_Grids; }
		const SceneObject<VolumeGrid>* FindGrid(const GridSource& source) const; // gia' caricata?
		const SceneObject<VolumeGrid>* FindGrid(const ObjectId& id) const;

		const SceneObject<MeshAsset>* FindMesh(const MeshSource& source) const; // gia' caricato?
		const SceneObject<MeshAsset>* FindMesh(const ObjectId& id) const;
		// Usata = citata da un materiale: solo una texture inutilizzata si puo' togliere
		bool IsTextureUsed(const ObjectId& id) const;

		// ---- modifica
		ObjectId AddMaterial(const Material& material, const std::string& name = {});
		void Set(const ObjectId& id, const Material& material);
		// Una texture per path e tipo: due materiali con la stessa immagine la condividono
		ObjectId RegisterTexture(const std::string& path, TextureKind kind);
		bool RemoveTexture(const ObjectId& id); // solo se inutilizzata: libera il suo layer
		ObjectId AddMesh(const MeshAsset& mesh, const std::string& name);
		// Gli asset di geometria ancora senza triangoli (letti da un file di scena), da riempire
		std::vector<MeshAsset*> MeshesWithoutGeometry();
		ObjectId AddGrid(const VolumeGrid& grid, const std::string& name);
		std::vector<VolumeGrid*> GridsWithoutData(); // come MeshesWithoutGeometry, per le griglie
		bool Rename(const ObjectId& id, const std::string& name); // false = non e' un asset

		void Clear();
		// Rimpiazza tutto con un'altra libreria (un file aperto): tutto risulta cambiato
		void Replace(AssetLibrary&& other);

		// I cambiamenti accumulati dall'ultima chiamata; li consuma il renderer
		uint32_t TakeChanges() { const uint32_t c = m_Changes; m_Changes = NoChange; return c; }
		// Cresce a ogni modifica, anche a quelle che non cambiano l'immagine (un nome): il documento
		// la confronta con quella dell'ultimo salvataggio per sapere se ci sono modifiche (Editor/Document.h).
		uint64_t Revision() const { return m_Revision; }

	private:
		friend class SceneSerializer; // legge e rimpiazza la libreria intera

		ObjectList<Material> m_Materials{ "Material" };
		ObjectList<Texture> m_Textures{ "Texture" };
		ObjectList<MeshAsset> m_Meshes{ "Mesh" };
		ObjectList<VolumeGrid> m_Grids{ "Grid" };
		void Touch(uint32_t changes) { m_Changes |= changes; m_Revision++; }

		uint64_t m_Revision = 0;
		uint32_t m_Changes = AssetChanges;
	};
}

#endif // ASSETS_ASSETLIBRARY_H

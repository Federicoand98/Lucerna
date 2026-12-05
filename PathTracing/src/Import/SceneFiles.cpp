#include "Import/SceneFiles.h"
#include "Core/Profiler.h"
#include "Import/Importer.h"
#include "Core/Paths.h"

#include <map>

namespace Lucerna {

	bool OpenFile(const std::string& file, Scene& scene, AssetLibrary& assets) {
		PROFILE_SCOPE("Import \xc2\xb7 " + std::filesystem::path(file).filename().string());
		const std::string path = CanonicalPath(file); // un modello e' lo stesso asset da qualunque path arrivi
		const Importer* importer = FindImporter(path);
		if (importer == nullptr) {
			std::cerr << "Open: nessun importer per " << path << std::endl;
			return false;
		}
		// Si legge tutto a parte: se il file non va, la scena corrente resta intatta
		AssetLibrary loaded;
		ImportedScene imported;
		if (!importer->Import(path, loaded, imported))
			return false;

		// Un OBJ senza MTL, o una primitive glTF senza materiale, non ha niente da mostrare:
		// riceve un materiale di default, come il grigio di Blender.
		ObjectId fallback;
		for (auto& instance : imported.Instances)
			if (instance.Data.Material.IsNil()) {
				if (fallback.IsNil())
					fallback = loaded.AddMaterial(CreateDefaultPrincipled(), "Default");
				instance.Data.Material = fallback;
			}

		// Una griglia senza materiale e' un fumo grigio, senza superficie (ADR 0028)
		ObjectId smoke;
		for (auto& volume : imported.Volumes)
			if (volume.Data.Material.IsNil()) {
				if (smoke.IsNil())
					smoke = loaded.AddMaterial(CreateDefaultVolume(), "Smoke");
				volume.Data.Material = smoke;
			}

		// Il file da' la posa e il campo visivo; l'obiettivo (profondita' di campo) non c'e' nei
		// formati che leggiamo, e resta quello di prima (ADR 0011).
		SceneCamera camera = scene.Camera();
		if (imported.Camera) {
			camera.Position = imported.Camera->Position;
			camera.Direction = imported.Camera->Direction;
			camera.VerticalFOV = imported.Camera->VerticalFOV;
		}

		assets.Replace(std::move(loaded));
		scene.Clear();
		scene.SetCamera(camera);
		scene.SetSun(imported.Sun.value_or(SunParams{}));
		scene.SetBackground(imported.Background.value_or(glm::vec3(0.6f, 0.7f, 0.9f)), scene.EnvironmentMapping());
		for (const auto& light : imported.Lights)
			scene.AddLight(light.Data, light.Name);
		for (const auto& instance : imported.Instances)
			scene.AddMesh(instance.Data, instance.Name);
		for (const auto& volume : imported.Volumes)
			scene.AddVolume(volume.Data, volume.Name);
		return true;
	}

	int AddFile(const std::string& file, Scene& scene, AssetLibrary& assets, const glm::mat4& placement, const ObjectId& material) {
		const std::string path = CanonicalPath(file);
		const Importer* importer = FindImporter(path);
		if (importer == nullptr) {
			std::cerr << "Add: nessun importer per " << path << std::endl;
			return -1;
		}
		ImportedScene imported;
		if (!importer->Import(path, assets, imported))
			return -1;

		int first = -1;
		for (auto instance : imported.Instances) {
			instance.Data.Transform = placement * instance.Data.Transform;
			if (instance.Data.Material.IsNil())
				instance.Data.Material = material;
			const int index = scene.AddMesh(instance.Data, instance.Name);
			if (first < 0)
				first = index;
		}
		for (auto light : imported.Lights) {
			light.Data.Position = glm::vec3(placement * glm::vec4(light.Data.Position, 1.0f));
			light.Data.Direction = glm::normalize(glm::mat3(placement) * light.Data.Direction);
			scene.AddLight(light.Data, light.Name);
		}
		// le griglie hanno un materiale volume: quello passato e' di superficie, quindi non lo prendono
		ObjectId smoke;
		for (auto volume : imported.Volumes) {
			volume.Data.Transform = placement * volume.Data.Transform;
			if (volume.Data.Material.IsNil()) {
				if (smoke.IsNil())
					smoke = assets.AddMaterial(CreateDefaultVolume(), "Smoke");
				volume.Data.Material = smoke;
			}
			scene.AddVolume(volume.Data, volume.Name);
		}
		return first;
	}

	// Gli asset senza geometria, raggruppati per file: ogni file lo rilegge il suo importer una volta
	bool LoadMissingGeometry(AssetLibrary& assets) {
		std::map<std::string, std::vector<MeshAsset*>> byFile;
		for (MeshAsset* asset : assets.MeshesWithoutGeometry())
			byFile[asset->Source.File].push_back(asset);

		bool ok = true;
		std::map<std::string, std::vector<VolumeGrid*>> gridsByFile;
		for (VolumeGrid* grid : assets.GridsWithoutData())
			gridsByFile[grid->Source.File].push_back(grid);
		for (const auto& [file, missing] : gridsByFile) {
			PROFILE_SCOPE("Load grids \xc2\xb7 " + std::filesystem::path(file).filename().string());
			const Importer* importer = FindImporter(file);
			if (importer == nullptr || !importer->LoadGrids(file, missing)) {
				std::cerr << "Griglia non trovata: " << file << std::endl;
				ok = false;
			}
		}
		for (const auto& [file, missing] : byFile) {
			PROFILE_SCOPE("Load geometry \xc2\xb7 " + std::filesystem::path(file).filename().string());
			const Importer* importer = FindImporter(file);
			if (importer == nullptr || !importer->LoadGeometry(file, missing)) {
				std::cerr << "Geometria non trovata: " << file << std::endl;
				ok = false;
			}
		}
		return ok;
	}
}

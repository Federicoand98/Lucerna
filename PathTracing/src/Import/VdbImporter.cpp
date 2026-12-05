// Le griglie VDB (ADR 0028): un .nvdb si legge con NanoVDB, che e' vendorizzato; un .vdb solo se la
// build ha trovato OpenVDB (LUCERNA_HAS_OPENVDB), e si converte in NanoVDB al caricamento. In ogni
// caso la griglia diventa un buffer NanoVDB, il formato che lo shader legge con PNanoVDB.

#include "Import/Importer.h"
#include "Core/Paths.h"

#include <nanovdb/NanoVDB.h>
#include <nanovdb/util/IO.h>
#ifdef LUCERNA_HAS_OPENVDB
#include <openvdb/openvdb.h>
#include <nanovdb/util/OpenToNanoVDB.h>
#endif

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cstring>

namespace Lucerna {

	namespace {
		// Il buffer di una griglia float nella VolumeGrid, con la scatola dei voxel attivi nello
		// spazio della griglia e il valore piu' alto
		bool FromHandle(const nanovdb::GridHandle<nanovdb::HostBuffer>& handle, VolumeGrid& out, const std::string& file) {
			const nanovdb::NanoGrid<float>* grid = handle.grid<float>();
			if (grid == nullptr) {
				std::cerr << "VDB: " << file << " non ha una griglia float" << std::endl;
				return false;
			}
			const auto box = grid->worldBBox();
			out.BoundsMin = glm::vec3(box.min()[0], box.min()[1], box.min()[2]);
			out.BoundsMax = glm::vec3(box.max()[0], box.max()[1], box.max()[2]);
			// il maggiorante del delta tracking: le statistiche che NanoVDB scrive con la griglia
			out.MaxValue = grid->tree().root().maximum();
			if (!(out.MaxValue > 0.0f)) {
				std::cerr << "VDB: " << file << " senza statistiche, uso 1 come massimo" << std::endl;
				out.MaxValue = 1.0f;
			}
			out.Data.assign((handle.size() + 3) / 4, 0u);
			std::memcpy(out.Data.data(), handle.data(), handle.size());
			return true;
		}

		// Quale griglia del file: quella chiesta, o "density", o la prima float
		std::string ChooseGrid(const std::vector<std::string>& names, const std::vector<bool>& isFloat, const std::string& wanted) {
			for (size_t i = 0; i < names.size(); i++)
				if (isFloat[i] && names[i] == wanted)
					return names[i];
			if (!wanted.empty())
				return {};
			for (size_t i = 0; i < names.size(); i++)
				if (isFloat[i] && names[i] == "density")
					return names[i];
			for (size_t i = 0; i < names.size(); i++)
				if (isFloat[i])
					return names[i];
			return {};
		}

		bool LoadNanoVdb(const std::string& file, const std::string& wanted, VolumeGrid& out) {
			try {
				std::vector<std::string> names;
				std::vector<bool> isFloat;
				for (const auto& meta : nanovdb::io::readGridMetaData(file)) {
					names.push_back(meta.gridName);
					isFloat.push_back(meta.gridType == nanovdb::GridType::Float);
				}
				const std::string name = ChooseGrid(names, isFloat, wanted);
				if (name.empty()) {
					std::cerr << "VDB: nessuna griglia float " << (wanted.empty() ? "" : "\"" + wanted + "\" ") << "in " << file << std::endl;
					return false;
				}
				out.Source.Grid = name;
				return FromHandle(nanovdb::io::readGrid<nanovdb::HostBuffer>(file, name), out, file);
			}
			catch (const std::exception& e) {
				std::cerr << "VDB: " << file << ": " << e.what() << std::endl;
				return false;
			}
		}

		bool LoadOpenVdb(const std::string& file, const std::string& wanted, VolumeGrid& out) {
#ifdef LUCERNA_HAS_OPENVDB
			try {
				openvdb::initialize();
				openvdb::io::File vdb(file);
				vdb.open();
				std::vector<std::string> names;
				std::vector<bool> isFloat;
				for (auto it = vdb.beginName(); it != vdb.endName(); ++it) {
					names.push_back(it.gridName());
					isFloat.push_back(vdb.readGridMetadata(it.gridName())->isType<openvdb::FloatGrid>());
				}
				const std::string name = ChooseGrid(names, isFloat, wanted);
				if (name.empty()) {
					std::cerr << "VDB: nessuna griglia float in " << file << std::endl;
					return false;
				}
				openvdb::GridBase::Ptr grid = vdb.readGrid(name);
				vdb.close();
				out.Source.Grid = name;
				return FromHandle(nanovdb::openToNanoVDB(grid), out, file);
			}
			catch (const std::exception& e) {
				std::cerr << "VDB: " << file << ": " << e.what() << std::endl;
				return false;
			}
#else
			(void)wanted; (void)out;
			std::cerr << "VDB: " << file << " e' un .vdb, e questa build non ha OpenVDB: convertilo in .nvdb, "
			          << "o installa OpenVDB (apt libopenvdb-dev, vcpkg openvdb) e riconfigura CMake" << std::endl;
			return false;
#endif
		}

		bool LoadGrid(const std::string& file, const std::string& wanted, VolumeGrid& out) {
			std::string extension = std::filesystem::path(file).extension().string();
			std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return extension == ".vdb" ? LoadOpenVdb(file, wanted, out) : LoadNanoVdb(file, wanted, out);
		}

		class VdbImporter : public Importer {
		public:
			const char* Name() const override { return "OpenVDB / NanoVDB"; }
			std::vector<std::string> Extensions() const override { return { ".nvdb", ".vdb" }; }

			// Un'istanza della griglia, scalata a circa 2 unita' e centrata sull'origine: i VDB
			// hanno le unita' del loro programma, spesso centinaia. La scala resta nel transform.
			bool Import(const std::string& path, AssetLibrary& assets, ImportedScene& scene) const override {
				VolumeGrid grid;
				grid.Source.File = path;
				if (!LoadGrid(path, "", grid))
					return false;
				ObjectId id;
				if (const auto* loaded = assets.FindGrid(grid.Source))
					id = loaded->Id;
				else
					id = assets.AddGrid(grid, std::filesystem::path(path).stem().string());

				const glm::vec3 extent = grid.BoundsMax - grid.BoundsMin;
				const float size = std::max({ extent.x, extent.y, extent.z, 1e-6f });
				const glm::vec3 center = 0.5f * (grid.BoundsMin + grid.BoundsMax);
				ImportedScene::Volume volume;
				volume.Name = std::filesystem::path(path).stem().string();
				volume.Data.Grid = id;
				volume.Data.Transform = glm::scale(glm::mat4(1.0f), glm::vec3(2.0f / size)) * glm::translate(glm::mat4(1.0f), -center);
				scene.Volumes.push_back(volume);
				return true;
			}

			bool LoadGeometry(const std::string&, const std::vector<MeshAsset*>& assets) const override {
				return assets.empty();
			}

			bool LoadGrids(const std::string& file, const std::vector<VolumeGrid*>& grids) const override {
				bool ok = true;
				for (VolumeGrid* grid : grids)
					ok &= LoadGrid(file, grid->Source.Grid, *grid);
				return ok;
			}
		};
	}

	std::unique_ptr<Importer> MakeVdbImporter() {
		return std::make_unique<VdbImporter>();
	}
}

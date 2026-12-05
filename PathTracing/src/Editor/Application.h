#pragma once

#ifndef APPLICATION_H
#define APPLICATION_H

#include "Editor/Preferences.h"
#include <iostream>
#include <filesystem>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"
#include <GLFW/glfw3.h>
#include "Vulkan/VulkanContext.h"
#include "Render/Renderer.h"
#include "Serialization/BuiltinScenes.h"
#include "Editor/Document.h"
#include "Editor/BlenderLink.h"
#include "Editor/Keymap.h"
#include <map>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include "Editor/Camera.h"
#include "ImGuizmo.h"
#include "ptpch.h"

/*
* @Class Application
* @brief The Application class is the main entry poiny for the application.
* 
* This class is responsible for initializating, running, and shutting down the application.
* 
* @member m_Renderer: An instance of the Renderer ckass that handles all rendering tasks.
* @member m_Camera: An instace of the Camera class that represents the camera in the 3D world.
* @member m_Scene, m_Assets: the scene description and the assets it references by id.
*/

namespace Lucerna {

	// I valori 0/1/2 combaciano con ObjectType dello shader (pickType).
	// Box non esiste nello shader: e' un gruppo di 6 quad, mappato lato CPU.
	enum class SelectionType {
		None = -1,
		Sphere = 0,
		Quad = 1,
		Mesh = 2,
		Box = 3,
		Light = 4,  // luce punto o spot: nessun raggio la colpisce, si seleziona dall'outliner
		Volume = 5  // istanza di una griglia VDB (ADR 0028): un Confine, si seleziona dall'outliner
	};

	// Cosa e' selezionato: il tipo e l'id dell'oggetto (issue #23). L'indice nella sua lista si
	// ricava quando serve (Application::IndexOf): cancellare un altro oggetto non lo sposta.
	struct Selection {
		SelectionType Type = SelectionType::None;
		ObjectId Id;

		bool IsValid() const { return Type != SelectionType::None && !Id.IsNil(); }
		// una sfera non ha orientamento, un box e' axis-aligned: niente rotazione.
		// La rotazione di una luce orienta lo spot.
		bool SupportsRotation() const { return Type == SelectionType::Quad || Type == SelectionType::Mesh || Type == SelectionType::Light || Type == SelectionType::Volume; }
	};

	// Le viste di debug del renderer (View > Debug view), nell'ordine di ViewSettings::AOVView
	inline const char* const AOV_NAMES[] = { "Beauty", "Albedo", "Normal", "Depth", "History", "SVGF variance", "SVGF history" };

	// Cosa chiede una scorciatoia del Profiler che ha bisogno della vista: la esegue il pannello
	enum class ProfilerRequest { None, ToggleLive, GoLive, Zoom2s, Zoom10s, Zoom1min, ZoomAll };

	struct ProfilerViewStats; // ProfilerPanel.cpp
	struct ProfilerRange;

	class Application {
	public:
		Application();
		~Application();

		static Application& Get();

		bool Initialize(int width, int height);
		void RunLoop();
		void Shutdown();

		GLFWwindow* GetWindow() const { return m_Window; }
	private:
		void CalculateTime();
		void RenderUI(float deltaTime);
		void Render(float deltaTime);
		void HandleCaptures();

		// ---- l'area di lavoro (Workspace.cpp): layout, menu, pannelli, sezioni delle proprieta'
		void BuildDefaultLayout(ImGuiID dockspace);
		void DrawStatusBar();
		void DrawEditMenu();
		void DrawAddMenu();
		void DrawViewMenu();
		void DrawHelpMenu();
		void DrawPreferencesWindow();
		void DrawOutlinerPanel();
		bool OutlinerGroup(const char* label, size_t count, bool defaultOpen);
		bool OutlinerRow(const char* icon, const ImVec4& iconColor, const std::string& name, bool selected, const char* note = nullptr);
		void DrawMaterialsPanel();
		void DrawViewportPanel(float deltaTime);
		void DrawViewportToolbar();
		void DrawHud();
		void DrawPropertiesPanel();
		void DrawObjectSection();
		void DrawMaterialSection();
		void DrawWorldSection();
		void DrawCameraSection();
		void DrawRenderSection();
		void DrawFilmSection();
		void DrawDeveloperSection();
		void DrawProfilerPanel();         // ProfilerPanel.cpp
		void DrawProfilerGraph(const ProfilerRange& range, float height);
		void DrawProfilerTables(const ProfilerRange& range);
		void DrawLoadingTab();
		void DrawMemoryTab();
		void DockProfilerUnderViewport(); // la prima volta, con un imgui.ini di prima del profiler
		std::string ProfilerHudLine(bool& warn) const; // la diagnosi per l'HUD
		void SaveProfilerReference(bool save);         // false = lo toglie
		std::string ProfilerSummaryText() const;       // Copy summary
		void WriteProfile(const std::string& path) const; // PT_PROFILE

		void DrawSelectionProperties();
		bool DrawMaterialEditor(Material& material, int index); // true = la copia e' cambiata
		void DrawTextureManager();
		ObjectId SelectedMaterial() const;   // il materiale dell'oggetto selezionato, nil se non ne ha
		void DrawDeletePopup();
		void DeleteSelection();
		bool CanDeleteSelection() const;
		int SelectionCollectionSize(SelectionType type) const;
		bool MaterialCombo(const char* label, ObjectId& material);
		bool TextureCombo(const char* label, ObjectId& texture, TextureKind kind);

		ObjectId EnsureMaterialExists();     // garantisce almeno un materiale, ne ritorna l'id
		glm::vec3 SpawnPosition() const;     // davanti alla camera

		// selezione + gizmo
		void UpdateSelection();
		void DrawGizmo();
		void SetSelectionFromPick(int objectType, int objectIndex);
		void ValidateSelection();
		void DrawSelectionOverlay();
		ImGuizmo::OPERATION EffectiveGizmoOperation() const;
		glm::vec3 GetSelectionPivot() const;
		void GetSelectionBounds(glm::vec3& outMin, glm::vec3& outMax) const;
		std::string GetSelectionLabel() const;
		std::string GetSelectionName() const;
		void ApplyDelta(const glm::mat4& delta);

		// Apre un file (rimpiazzando la scena) e registra path+mtime per il live-link;
		// PollLiveLink controlla ogni frame se il file e' cambiato e in tal caso lo riapre.
		// ---- documento (il menu File)
		bool OpenDocument(const std::string& path, bool remember = true); // remember: in Open Recent
		// Blender (ADR 0024): lo lancia collegato, e ogni frame applica l'export nuovo
		void OpenInBlender();
		void PollBlender();
		void DrawBlenderStatus(); // l'indicatore nella status bar
		bool LoadBuiltinScene(int index);
		void NewDocument();
		bool SaveDocument();      // riscrive il file aperto, o chiede dove salvare
		bool SaveDocumentAs();
		void WhenSaved(std::function<void()> action); // chiede di salvare prima di un'azione che butta via le modifiche
		void DrawSavePrompt();
		void ShowOpenDialog();
		void DrawMainMenu();
		// ---- azioni e scorciatoie (Actions.cpp, ADR 0027)
		void RegisterActions();
		void HandleShortcuts();
		bool MenuAction(const char* id); // la voce di menu di un'azione, col suo tasto
		void DrawAddItems();
		void DuplicateSelection();
		void DrawKeymapSection();
		void ActionTooltip(const char* id, const char* text = nullptr); // sull'ultimo widget: cosa fa e il suo tasto
		void OpenPreferences(int section);
		CameraKeys NavigationKeys() const;
		void UpdateWindowTitle();
		// ---- finestra (ADR 0021): la barra del titolo disegnata dall'app e la scala HiDPI
		void ApplyUiScale();        // font, stile e scala del framebuffer alla scala del monitor attuale
		void RebuildUiForScale();   // dopo un cambio di monitor con un'altra scala
		void DrawWindowControls();  // riduci, ingrandisci, chiudi, nella barra dei menu
		void HandleWindowEdges();   // i bordi che ridimensionano una finestra senza cornice
		static void OnContentScale(GLFWwindow* window, float x, float y);
		void RememberRecent(const std::string& path);
		void PollLiveLink();
		static std::vector<std::string> FileFilters(); // per il file dialog, dal registry degli importer
	private:
		Selection m_Selection;
		ImGuizmo::OPERATION m_GizmoOperation = ImGuizmo::TRANSLATE;
		glm::mat4 m_GizmoMatrix{ 1.0f };

		// Rettangolo a schermo dell'immagine path-traced dentro la finestra "Viewport".
		// La 3D view non e' il background: e' una AddImage in un pannello ImGui, quindi
		// picking, gizmo e overlay devono essere ancorati a QUESTO rettangolo.
		ImVec2 m_ViewportPos{ 0.0f, 0.0f };
		ImVec2 m_ViewportSize{ 0.0f, 0.0f };
		bool m_ViewportHovered = false;

		// I pannelli (redesign, concept A) e la sezione delle proprieta' aperta
		enum class PropertiesTab { Object, Material, World, Camera, Render, Film, Developer };
		PropertiesTab m_PropertiesTab = PropertiesTab::Object;
		bool m_ShowOutliner = true, m_ShowMaterials = true, m_ShowProperties = true;
		bool m_ShowHud = true, m_ShowDeveloper = false, m_ShowPreferences = false;
		// Il profiler (issue #31, ADR 0023): se ha il focus Esc torna al live invece di deselezionare
		bool m_ShowProfiler = false, m_ProfilerDockChecked = false, m_ProfilerFocused = false, m_FocusProfiler = false;
		// La vista del grafico sullo storico, in numeri di giro (Profiler::FirstFrame): live segue
		// il presente; se no la vista finisce a m_ProfilerEnd. Span e' quanti frame si vedono,
		// YMax la scala verticale (0 = automatica), Pinned il frame fissato col clic (-1 nessuno).
		bool m_ProfilerLive = true;
		double m_ProfilerEnd = 0.0, m_ProfilerSpan = 600.0;
		float m_ProfilerYMax = 0.0f;
		int64_t m_ProfilerPinned = -1;
		// le statistiche del range visibile, ricalcolate solo quando serve (ProfilerPanel.cpp)
		std::shared_ptr<ProfilerViewStats> m_ProfilerStats;
		bool m_ProfilerStatsDirty = true;
		int m_ProfilerTab = 0; // 0 Frame, 1 Loading, 2 Memory
		ProfilerRequest m_ProfilerRequest = ProfilerRequest::None;
		std::unordered_set<std::string> m_ProfilerCollapsed; // le righe chiuse della tabella CPU, per percorso
		// Il riferimento A/B: la media di ogni riga quando lo si e' salvato; frame 0 = nessuno
		std::unordered_map<std::string, float> m_ProfilerReference;
		float m_ProfilerReferenceFrameMs = 0.0f;
		// Le scorciatoie (ADR 0027): il registro, l'azione che aspetta un tasto nelle Preferences,
		// le azioni che hanno perso il loro tasto (col tasto perso), il filtro della tabella
		Keymap m_Keymap;
		std::string m_CapturingAction;
		std::map<std::string, std::string> m_KeymapLost;
		char m_KeymapFilter[64] = {};
		bool m_OpenAddPopup = false;
		int m_PreferencesSection = 0; // 0 Interface, 1 System, 2 Keymap
		bool m_HudClicked = false; // un clic sull'HUD apre il profiler e non fa picking
		bool m_ResetLayout = false;
		// Il materiale aperto nella sezione Material: quello cliccato nel pannello, o quello
		// dell'oggetto selezionato quando la selezione cambia (m_MaterialFollowsSelection)
		ObjectId m_EditedMaterial;
		ObjectId m_MaterialFollowsSelection;
		std::string m_IniPath;           // imgui.ini nella cartella dell'utente: ImGui ne tiene il puntatore
		float m_UiScale = 1.0f;          // la scala delle misure della UI, in coordinate della finestra
		float m_FramebufferScale = 1.0f; // pixel del framebuffer per unita' della finestra (Wayland HiDPI)
		bool m_CustomTitleBar = false;   // finestra senza cornice: la barra e' quella dei menu
		bool m_RescaleRequested = false;
		int m_WindowEdges = 0;           // i bordi sotto il mouse (GLFW_WINDOW_EDGE_*), 0 = nessuno
		ImGui_ImplVulkan_InitInfo m_ImGuiVulkanInfo{};

		// La richiesta e' separata dallo stato "aperta" perche' OpenPopup usa l'ID stack
		// della finestra corrente: chiamandola dal bottone dentro "Settings" produrrebbe un
		// ID diverso da quello della modale, disegnata a livello top. Quindi si alza solo
		// un flag e la OpenPopup la fa sempre DrawDeletePopup.
		bool m_DeleteRequested = false;
		bool m_ShowDeletePopup = false;   // finche' e' vero, le scorciatoie sono sospese

		// DOF: "pick per fuoco". Armato dal bottone, il click successivo nel viewport
		// mette a fuoco il punto colpito invece di selezionare. m_PickForFocus ricorda,
		// mentre il pick e' in volo (risultato pronto il frame dopo), che era per il fuoco.
		bool m_FocusPickArmed = false;
		bool m_PickForFocus = false;

		// salva/carica scena

		// creazione oggetti
		ObjectId m_NewObjectMaterial;
		std::vector<std::string> m_TextureFiles;
		int m_SelectedTextureFile = 0;

		// diagnostica del picking (View > Developer)
		glm::ivec2 m_LastPickPixel{ -1, -1 };
		int m_LastPickType = -1;
		int m_LastPickIndex = -1;
		int m_PickRequestCount = 0;

		VulkanContext m_Vulkan;
		VkDescriptorPool m_ImGuiPool = VK_NULL_HANDLE;
		bool m_ScreenshotRequested = false;
		// The denoiser Alt+D goes back to: the last non-Off one of the session, never saved
		DenoiserType m_LastDenoiser = DenoiserType::Svgf;
		void ToggleDenoiser();
		// The SVGF debug views (5, 6) need SVGF as the denoiser
		bool AovViewAvailable(int view) const { return view < 5 || m_Renderer.Settings.Denoiser == DenoiserType::Svgf; }
		// PT_ORBIT: the camera orbits the center of the scene for a number of frames (headless tests)
		float m_OrbitDegrees = 0.0f;
		int m_OrbitFrames = 0;
		std::optional<glm::vec3> m_OrbitCenter;
		void OrbitStep();

		Renderer m_Renderer;
		Camera m_Camera;
		Scene m_Scene;          // la descrizione della scena (issue #29)
		AssetLibrary m_Assets;  // geometria, materiali e texture che la scena cita per id

		// Live-link glTF (ADR 0003): il renderer osserva il file caricato e lo ricarica quando
		// cambia (tipicamente perche' Blender l'ha ri-esportato su save). Read-only verso Blender.
		Document m_Document;                            // il file aperto e se ci sono modifiche da salvare
		std::function<void()> m_PendingAction;          // in attesa della risposta a "Save changes?"
		bool m_SavePromptRequested = false;
		std::string m_WindowTitle;
		std::vector<BuiltinScene> m_BuiltinScenes;     // res/scenes/builtin (issue #28)
		int m_CurrentScene = -1;                        // in m_BuiltinScenes, -1 = un file aperto o caricato
		std::string m_WatchPath;                        // il file aperto, vuoto = nessuno
		bool m_LiveLink = true;
		BlenderLink m_Blender;
		bool m_DocumentFromBlender = false; // il documento e' l'export di Blender: un sync lo sostituisce senza chiedere
		std::string m_LinkedBlend;          // il .blend di quell'export: un altro .blend riprende la sua camera
		std::string m_BlenderError;         // l'ultimo problema nel lanciarlo, mostrato nelle preferenze                         // riapre il file quando cambia
		std::filesystem::file_time_type m_WatchMtime{}; // ultimo timestamp visto
		bool m_IsRunning;
		Preferences m_Preferences;
		// La texture ImGui dell'immagine del renderer, e la versione dell'immagine a cui si riferisce
		VkDescriptorSet m_DisplaySet = VK_NULL_HANDLE;
		uint32_t m_DisplayVersion = 0;
		ImTextureID DisplayTexture();
		SceneCamera m_LastShot;

		// Selezione per id (issue #23)
		ObjectId IdOf(SelectionType type, int index) const;
		int IndexOf(const Selection& selection) const; // -1 se l'oggetto non c'e' piu'
		Selection Select(SelectionType type, int index) const { return { type, IdOf(type, index) }; }
		int SelectedIndex() const { return IndexOf(m_Selection); }
		std::string ObjectName(const Selection& selection) const;
		// Campo "Name": rinomina all'uscita dal campo, con il nome reso unico dalla lista
		void NameField(const ObjectId& id, const std::string& name);
		std::unordered_map<ObjectId, std::array<char, 128>> m_NameBuffers; // l'inquadratura del frame scorso: se cambia da fuori, la vista la segue
		void SyncCameras(bool viewMoved);
		bool m_Vsync = true; // effettivo: PT_NOVSYNC lo spegne per la sessione senza toccare le preferenze
		float m_Timer = 0.0f;
		float m_DeltaTime = 0.0f;
		float m_ResetTimer = 0.0f;
		float m_LastFrameTime = 0.0f;
		int m_NFrames = 0;
		double m_FPS = 0.0f;
		int m_Width;
		int m_Height;
		uint32_t m_ViewportWidth = 0;
		uint32_t m_ViewportHeight = 0;
		GLFWwindow* m_Window;
	};
}

#endif // APPLICATION_H

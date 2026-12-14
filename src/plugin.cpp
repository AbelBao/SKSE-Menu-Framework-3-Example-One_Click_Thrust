#include "PCH.h"
#include "Plugin.h"
#include "SKSEMenuFramework.h"
 
#include <Windows.h>
#undef GetObject
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
 
namespace OneClickThrust
{
    using Clock = std::chrono::steady_clock;
    using Ms = std::chrono::milliseconds;
 
    // Canal DLL -> OAR: un actor value libre del jugador. No necesita Nemesis/Pandora.
    // Si otro mod usa Variable09, cambia esta línea (kVariable01..kVariable10).
    constexpr auto kThrustAV = RE::ActorValue::kVariable09;
 
    // kCombo = sin gesto de ratón: se respeta la secuencia del juego (derecha, izquierda...)
    enum class Side : int { kNone = 0, kRight = 1, kLeft = 2, kCombo = 3 };
 
    inline uint32_t triggerKeyCode = 260;   // 260 = Mouse 5, 259 = Mouse 4
    inline uint32_t modifierKeyCode = 0;    // 0 = Off, 56 = LAlt, 86 = '<'
    inline uint32_t lastDetectedKey = 0;
    inline int thrustWindowMs = 400;        // tiempo que sigue activa la estocada del botón
    inline int flickThreshold = 20;         // movimiento horizontal mínimo del ratón
    inline int flickMemoryMs = 400;         // cuánto se recuerda el gesto
    inline char statusMessage[256] = "Listo";
 
    inline bool isTriggerActive = false;
    inline bool isModifierHeld = false;
    inline bool isIDAInstalled = false;
    inline bool isCFPAOLinked = false;
    inline bool isMCOorBFCOInstalled = false;
 
    inline int flickAccum = 0;
    inline Side flickSide = Side::kCombo;
    inline Side lastThrustSide = Side::kNone;
    inline Clock::time_point lastMouseMove{};
    inline Clock::time_point lastFlick{};
 
    // ---------------------------------------------------------------- Rutas e INI
 
    std::filesystem::path GetDllFolder()
    {
        HMODULE hMod = nullptr;
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&GetDllFolder),
            &hMod);
        char dllPath[MAX_PATH]{};
        GetModuleFileNameA(hMod, dllPath, MAX_PATH);
        return std::filesystem::path(dllPath).parent_path();
    }
 
    std::filesystem::path GetModRootFolder()
    {
        std::filesystem::path dllDir = GetDllFolder();
        if (dllDir.filename() == "Plugins" && dllDir.parent_path().filename() == "SKSE") {
            return dllDir.parent_path().parent_path();
        }
        return dllDir;
    }
 
    std::string GetGameRootDir()
    {
        char exePath[MAX_PATH]{};
        GetModuleFileNameA(nullptr, exePath, MAX_PATH);
        return std::filesystem::path(exePath).parent_path().string();
    }
 
    std::string GetIniFullPath()
    {
        return (GetDllFolder() / "OneClickThrust.ini").string();
    }
 
    void SaveSettings()
    {
        std::string path = GetIniFullPath();
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "w") == 0 && f) {
            fprintf(f, "[Settings]\n");
            fprintf(f, "TriggerKeyCode=%u\n", triggerKeyCode);
            fprintf(f, "ModifierKeyCode=%u\n", modifierKeyCode);
            fprintf(f, "ThrustWindowMs=%d\n", thrustWindowMs);
            fprintf(f, "FlickThreshold=%d\n", flickThreshold);
            fprintf(f, "FlickMemoryMs=%d\n", flickMemoryMs);
            fclose(f);
            snprintf(statusMessage, sizeof(statusMessage), "Guardado en: %s", path.c_str());
        } else {
            snprintf(statusMessage, sizeof(statusMessage), "Error al guardar en: %s", path.c_str());
        }
    }
 
    void LoadSettings()
    {
        std::string path = GetIniFullPath();
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "r") == 0 && f) {
            char line[256]{};
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "TriggerKeyCode=", 15) == 0) {
                    triggerKeyCode = static_cast<uint32_t>(strtoul(line + 15, nullptr, 10));
                } else if (strncmp(line, "ModifierKeyCode=", 16) == 0) {
                    modifierKeyCode = static_cast<uint32_t>(strtoul(line + 16, nullptr, 10));
                } else if (strncmp(line, "ThrustWindowMs=", 15) == 0) {
                    thrustWindowMs = atoi(line + 15);
                } else if (strncmp(line, "FlickThreshold=", 15) == 0) {
                    flickThreshold = atoi(line + 15);
                } else if (strncmp(line, "FlickMemoryMs=", 14) == 0) {
                    flickMemoryMs = atoi(line + 14);
                }
            }
            fclose(f);
        } else {
            SaveSettings();
        }
    }
 
    // ---------------------------------------------------------------- Submods de OAR
 
    bool LinkAnimationFile(const std::filesystem::path& a_sourceHkx, const std::filesystem::path& a_targetHkx)
    {
        std::error_code ec;
        if (!std::filesystem::exists(a_sourceHkx, ec)) return false;
        if (std::filesystem::exists(a_targetHkx, ec)) std::filesystem::remove(a_targetHkx, ec);
 
        std::filesystem::create_symlink(a_sourceHkx, a_targetHkx, ec);
        if (!ec) return true;
 
        if (CreateHardLinkA(a_targetHkx.string().c_str(), a_sourceHkx.string().c_str(), nullptr)) return true;
 
        std::filesystem::copy_file(a_sourceHkx, a_targetHkx, std::filesystem::copy_options::overwrite_existing, ec);
        return !ec;
    }
 
    // a_rightSlot / a_leftSlot: qué estocada se ve cuando el juego pide el ataque derecho / izquierdo
    bool WriteSubmod(const std::filesystem::path& a_root, const char* a_name, Side a_side,
                     const std::filesystem::path& a_rightSlot, const std::filesystem::path& a_leftSlot)
    {
        std::error_code ec;
        const auto folder = a_root / a_name;
        std::filesystem::create_directories(folder, ec);
 
        std::ofstream json(folder / "config.json");
        if (!json.is_open()) return false;
 
        // Claves que OAR lee de verdad: "actorValue"/"actorValueType" y "value"
        json << "{\n"
             << "  \"name\": \"" << a_name << "\",\n"
             << "  \"priority\": 950000,\n"
             << "  \"conditions\": [\n"
             << "    {\n"
             << "      \"condition\": \"CompareValues\",\n"
             << "      \"requiredVersion\": \"1.0.0.0\",\n"
             << "      \"Value A\": { \"actorValue\": " << static_cast<int>(kThrustAV)
             << ", \"actorValueType\": \"Value\" },\n"
             << "      \"Comparison\": \"==\",\n"
             << "      \"Value B\": { \"value\": " << static_cast<int>(a_side) << ".0 }\n"
             << "    }\n"
             << "  ]\n"
             << "}\n";
 
        bool linked = true;
        for (auto file : { "2hm_attackright.hkx", "2hm_attackrightintro.hkx" }) {
            linked &= LinkAnimationFile(a_rightSlot, folder / file);
        }
        for (auto file : { "2hm_attackleft.hkx", "2hm_attackleftintro.hkx" }) {
            linked &= LinkAnimationFile(a_leftSlot, folder / file);
        }
        return linked;
    }
 
    void SetupAdaptiveOARSubmods()
    {
        namespace fs = std::filesystem;
        std::error_code ec;
 
        fs::path dataOarBase = fs::path(GetGameRootDir()) / "Data" / "meshes" / "actors" / "character" / "_1stperson" / "animations" / "OpenAnimationReplacer";
        fs::path cfpaoRight = dataOarBase / "CFPAO" / "2hSwordTh" / "_variants_2hm_attackright" / "2hm_attackright.hkx";
        fs::path cfpaoLeft  = dataOarBase / "CFPAO" / "2hSwordTh" / "_variants_2hm_attackleft"  / "2hm_attackleft.hkx";
 
        fs::path modOarRoot = GetModRootFolder() / "meshes" / "actors" / "character" / "_1stperson" / "animations" / "OpenAnimationReplacer" / "OneClickThrust";
 
        if (fs::exists(modOarRoot, ec)) {
            fs::remove_all(modOarRoot, ec);
        }
 
        isCFPAOLinked = false;
        if (!fs::exists(cfpaoRight, ec) || !fs::exists(cfpaoLeft, ec)) {
            logger::warn("No encuentro las animaciones CFPAO. Derecha: {} | Izquierda: {}",
                fs::exists(cfpaoRight, ec), fs::exists(cfpaoLeft, ec));
            return;
        }
 
        fs::create_directories(modOarRoot, ec);
        std::ofstream rootJson(modOarRoot / "config.json");
        rootJson << "{\n"
                 << "  \"name\": \"One-Click Thrust SKSE\",\n"
                 << "  \"author\": \"AbelBao\",\n"
                 << "  \"description\": \"Auto-linked thrust animations.\"\n"
                 << "}\n";
        rootJson.close();
 
        const bool right = WriteSubmod(modOarRoot, "ThrustRight", Side::kRight, cfpaoRight, cfpaoRight);
        const bool left  = WriteSubmod(modOarRoot, "ThrustLeft",  Side::kLeft,  cfpaoLeft,  cfpaoLeft);
        const bool combo = WriteSubmod(modOarRoot, "ThrustCombo", Side::kCombo, cfpaoRight, cfpaoLeft);
        isCFPAOLinked = right && left && combo;
        logger::info("Submods de estocada creados. Estado: {}", isCFPAOLinked);
    }
 
    // ---------------------------------------------------------------- Lado y ataque
 
    void SetThrustSide(Side a_side)
    {
        if (auto player = RE::PlayerCharacter::GetSingleton()) {
            player->AsActorValueOwner()->SetActorValue(kThrustAV, static_cast<float>(a_side));
            if (a_side != Side::kNone) lastThrustSide = a_side;
        }
    }
 
    void TrackMouse(int a_dx)
    {
        if (a_dx == 0) return;
        const auto now = Clock::now();
 
        // Una pausa o un cambio de sentido empiezan un gesto nuevo
        if (now - lastMouseMove > Ms(80) || (a_dx > 0) != (flickAccum > 0)) {
            flickAccum = 0;
        }
        lastMouseMove = now;
        flickAccum += a_dx;
 
        if (std::abs(flickAccum) >= flickThreshold) {
            flickSide = flickAccum > 0 ? Side::kRight : Side::kLeft;  // si sale al revés, usa <
            lastFlick = now;
        }
    }
 
    Side CurrentSide()
    {
        return (Clock::now() - lastFlick <= Ms(flickMemoryMs)) ? flickSide : Side::kCombo;
    }
 
    bool HasGreatsword(RE::PlayerCharacter* a_player)
    {
        auto item = a_player->GetEquippedObject(false);
        auto weapon = item ? item->As<RE::TESObjectWEAP>() : nullptr;
        return weapon && weapon->IsTwoHandedSword();
    }
 
    // Ejecuta la acción de ataque del juego (como un clic), no solo la animación
    bool PerformAction(RE::PlayerCharacter* a_player, RE::DEFAULT_OBJECT a_actionId)
    {
        auto defaults = RE::BGSDefaultObjectManager::GetSingleton();
        auto form = defaults ? defaults->GetObject(a_actionId) : nullptr;
        auto action = form ? form->As<RE::BGSAction>() : nullptr;
        if (!action) return false;
 
        auto data = RE::TESActionData::Create();
        if (!data) return false;
        data->source.reset(a_player);
        data->action = action;
        const bool ok = data->Process();
        data->~TESActionData();
        RE::free(data);
        return ok;
    }
 
    void ExecuteThrust()
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        if (isTriggerActive || !player || !player->IsWeaponDrawn() || !HasGreatsword(player)) {
            return;
        }
 
        isTriggerActive = true;
        const Side side = CurrentSide();
 
        SKSE::GetTaskInterface()->AddTask([side]() {
            auto pc = RE::PlayerCharacter::GetSingleton();
            if (!pc) return;
            SetThrustSide(side);
            // Sin CFPAO: ataque potente vanilla como alternativa
            const bool ok = PerformAction(pc, isCFPAOLinked ? RE::DEFAULT_OBJECT::kActionRightAttack
                                                            : RE::DEFAULT_OBJECT::kActionRightPowerAttack);
            logger::info("Boton de estocada: lado={}, accion aceptada={}", static_cast<int>(side), ok);
        });
 
        std::thread([ms = thrustWindowMs]() {
            std::this_thread::sleep_for(Ms(ms));
            SKSE::GetTaskInterface()->AddTask([]() {
                isTriggerActive = false;
                SetThrustSide(isModifierHeld ? CurrentSide() : Side::kNone);
            });
        }).detach();
    }
 
    // ---------------------------------------------------------------- Entrada
 
    class InputSink : public RE::BSTEventSink<RE::InputEvent*>
    {
    public:
        static InputSink* GetSingleton()
        {
            static InputSink singleton;
            return &singleton;
        }
 
        RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_events, RE::BSTEventSource<RE::InputEvent*>*) override
        {
            if (!a_events || isMCOorBFCOInstalled) {
                return RE::BSEventNotifyControl::kContinue;
            }
 
            auto ui = RE::UI::GetSingleton();
            const bool blocked = (ui && ui->GameIsPaused()) ||
                (SKSEMenuFramework::IsInstalled() && SKSEMenuFramework::IsAnyBlockingWindowOpened());
 
            for (auto event = *a_events; event; event = event->next) {
                if (event->GetEventType() == RE::INPUT_EVENT_TYPE::kMouseMove) {
                    if (!blocked) TrackMouse(static_cast<RE::MouseMoveEvent*>(event)->mouseInputX);
                    continue;
                }
 
                auto button = event->AsButtonEvent();
                if (!button) continue;
 
                uint32_t key = button->GetIDCode();
                if (button->GetDevice() == RE::INPUT_DEVICE::kMouse) key += 256;
                if (button->IsDown()) lastDetectedKey = key;
 
                if (modifierKeyCode > 0 && key == modifierKeyCode) {
                    if (button->IsDown() && !blocked) {
                        isModifierHeld = true;
                        SetThrustSide(CurrentSide());
                    } else if (button->IsUp()) {
                        isModifierHeld = false;
                        if (!isTriggerActive) SetThrustSide(Side::kNone);
                    }
                    continue;
                }
 
                if (blocked || !button->IsDown()) continue;
 
                auto userEvents = RE::UserEvents::GetSingleton();
                if (triggerKeyCode > 0 && key == triggerKeyCode) {
                    ExecuteThrust();
                } else if (isModifierHeld && userEvents && button->QUserEvent() == userEvents->rightAttack) {
                    SetThrustSide(CurrentSide());  // el lado se fija justo al hacer clic
                }
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };
 
    // ---------------------------------------------------------------- Menú y arranque
 
    const char* SideName(Side a_side)
    {
        switch (a_side) {
        case Side::kRight: return "Derecha";
        case Side::kLeft:  return "Izquierda";
        case Side::kCombo: return "Combo (sin gesto)";
        default:           return "-";
        }
    }
 
    void __stdcall RenderMenu()
    {
        ImGuiMCP::Text("One-Click Thrust SKSE");
        ImGuiMCP::Text("CFPAO: %s | IDA: %s | MCO/BFCO: %s",
            isCFPAOLinked ? "Enlazado" : "No detectado",
            isIDAInstalled ? "Detectado" : "No detectado",
            isMCOorBFCOInstalled ? "Detectado (mod desactivado)" : "No");
        ImGuiMCP::Text("Ultima tecla/boton detectado: %u", lastDetectedKey);
        ImGuiMCP::Text("Ultimo lado de estocada: %s", SideName(lastThrustSide));
        ImGuiMCP::Separator();
 
        int tempTrigger = static_cast<int>(triggerKeyCode);
        if (ImGuiMCP::InputInt("Boton Estocada 1-Clic (0=Off, 259=M4, 260=M5)", &tempTrigger)) {
            if (tempTrigger >= 0) triggerKeyCode = static_cast<uint32_t>(tempTrigger);
        }
 
        int tempMod = static_cast<int>(modifierKeyCode);
        if (ImGuiMCP::InputInt("Tecla Modificadora Opcional (0=Off, 56=LAlt, 86=<)", &tempMod)) {
            if (tempMod >= 0) modifierKeyCode = static_cast<uint32_t>(tempMod);
        }
 
        ImGuiMCP::SliderInt("Duracion estocada del boton (ms)", &thrustWindowMs, 150, 1000);
        ImGuiMCP::SliderInt("Umbral del raton (menor = mas sensible)", &flickThreshold, 5, 100);
        ImGuiMCP::SliderInt("Memoria del gesto (ms)", &flickMemoryMs, 100, 1000);
 
        if (ImGuiMCP::Button("Guardar Configuracion")) {
            SaveSettings();
        }
        ImGuiMCP::TextDisabled("%s", statusMessage);
    }
 
    void OnSKSEMessage(SKSE::MessagingInterface::Message* a_msg)
    {
        switch (a_msg->type) {
        case SKSE::MessagingInterface::kInputLoaded:
            if (auto input = RE::BSInputDeviceManager::GetSingleton()) {
                input->AddEventSink(InputSink::GetSingleton());
            }
            break;
        case SKSE::MessagingInterface::kDataLoaded:
            isIDAInstalled = (GetModuleHandleA("IntuitiveDirectionalAttacks.dll") != nullptr);
            isMCOorBFCOInstalled = (GetModuleHandleA("Attack.dll") != nullptr) ||
                                   (GetModuleHandleA("BFCO.dll") != nullptr) ||
                                   (GetModuleHandleA("SkySA.dll") != nullptr);
            logger::info("OneClickThrust listo. CFPAO: {}, IDA: {}, MCO/BFCO: {}", isCFPAOLinked, isIDAInstalled, isMCOorBFCOInstalled);
            break;
        case SKSE::MessagingInterface::kPostLoadGame:
        case SKSE::MessagingInterface::kNewGame:
            // El actor value se guarda en la partida: se limpia al cargar
            isModifierHeld = false;
            isTriggerActive = false;
            SetThrustSide(Side::kNone);
            break;
        }
    }
}
 
SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SKSE::Init(a_skse);
    SetupLog();
    OneClickThrust::LoadSettings();
    OneClickThrust::SetupAdaptiveOARSubmods();
 
    if (auto messaging = SKSE::GetMessagingInterface()) {
        messaging->RegisterListener(OneClickThrust::OnSKSEMessage);
    }
 
    if (SKSEMenuFramework::IsInstalled()) {
        SKSEMenuFramework::SetSection("One-Click Thrust");
        SKSEMenuFramework::AddSectionItem("Configuracion", OneClickThrust::RenderMenu);
    }
 
    return true;
}

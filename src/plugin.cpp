#include "PCH.h"
#include "Plugin.h"
#include "SKSEMenuFramework.h"

#include <Windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>

namespace OneClickThrust
{
    inline uint32_t triggerKeyCode = 260;   // 260 = Mouse 5 (Lateral adelante), 259 = Mouse 4
    inline uint32_t modifierKeyCode = 0;    // 0 = Off, 56 = LAlt, 86 = '<'
    inline uint32_t lastDetectedKey = 0;
    inline int holdDurationMs = 180;
    inline char statusMessage[256] = "Listo";

    inline bool isTriggerActive = false;
    inline bool isModifierHeld = false;
    inline bool preferLeftSide = false;
    inline bool isIDAInstalled = false;
    inline bool isCFPAOLinked = false;
    inline bool isMCOorBFCOInstalled = false;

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
            fprintf(f, "HoldDurationMs=%d\n", holdDurationMs);
            fclose(f);
            snprintf(statusMessage, sizeof(statusMessage), "Guardado en: %s", path.c_str());
            logger::info("Configuracion guardada en {}", path);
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
                } else if (strncmp(line, "HoldDurationMs=", 15) == 0) {
                    holdDurationMs = atoi(line + 15);
                }
            }
            fclose(f);
        } else {
            SaveSettings();
        }
    }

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

    void WriteOARSubmodJson(const std::filesystem::path& a_folder, const char* a_name, int a_priority, int a_leftIntVal)
    {
        std::ofstream subJson(a_folder / "config.json");
        if (subJson.is_open()) {
            subJson << "{\n"
                    << "  \"name\": \"" << a_name << "\",\n"
                    << "  \"priority\": " << a_priority << ",\n"
                    << "  \"conditions\": [\n"
                    << "    {\n"
                    << "      \"condition\": \"CompareValues\",\n"
                    << "      \"requiredVersion\": \"1.0.0.0\",\n"
                    << "      \"Value A\": {\n"
                    << "        \"type\": \"GraphVariable\",\n"
                    << "        \"Graph variable\": \"bOneClickThrust\",\n"
                    << "        \"Graph variable type\": \"Bool\"\n"
                    << "      },\n"
                    << "      \"Comparison\": \"==\",\n"
                    << "      \"Value B\": {\n"
                    << "        \"type\": \"Static\",\n"
                    << "        \"Static value\": 1.0\n"
                    << "      }\n"
                    << "    },\n"
                    << "    {\n"
                    << "      \"condition\": \"CompareValues\",\n"
                    << "      \"requiredVersion\": \"1.0.0.0\",\n"
                    << "      \"Value A\": {\n"
                    << "        \"type\": \"GraphVariable\",\n"
                    << "        \"Graph variable\": \"iThrustLeft\",\n"
                    << "        \"Graph variable type\": \"Int\"\n"
                    << "      },\n"
                    << "      \"Comparison\": \"==\",\n"
                    << "      \"Value B\": {\n"
                    << "        \"type\": \"Static\",\n"
                    << "        \"Static value\": " << a_leftIntVal << ".0\n"
                    << "      }\n"
                    << "    }\n"
                    << "  ]\n"
                    << "}\n";
            subJson.close();
        }
    }

    void SetupAdaptiveOARSubmods()
    {
        namespace fs = std::filesystem;
        std::error_code ec;

        fs::path dataOarBase = fs::path(GetGameRootDir()) / "Data" / "meshes" / "actors" / "character" / "_1stperson" / "animations" / "OpenAnimationReplacer";
        fs::path cfpaoRight = dataOarBase / "CFPAO" / "2hSwordTh" / "_variants_2hm_attackright" / "2hm_attackright.hkx";
        fs::path cfpaoLeft  = dataOarBase / "CFPAO" / "2hSwordTh" / "_variants_2hm_attackleft"  / "2hm_attackleft.hkx";

        fs::path modOarRoot = GetModRootFolder() / "meshes" / "actors" / "character" / "_1stperson" / "animations" / "OpenAnimationReplacer" / "OneClickThrust";
        fs::path folderRight = modOarRoot / "GreatswordThrustRight";
        fs::path folderLeft  = modOarRoot / "GreatswordThrustLeft";

        if (fs::exists(modOarRoot, ec)) {
            fs::remove_all(modOarRoot, ec);
        }

        if (fs::exists(cfpaoRight, ec) || fs::exists(cfpaoLeft, ec)) {
            fs::create_directories(folderRight, ec);
            fs::create_directories(folderLeft, ec);

            std::ofstream rootJson(modOarRoot / "config.json");
            if (rootJson.is_open()) {
                rootJson << "{\n"
                         << "  \"name\": \"One-Click Thrust SKSE\",\n"
                         << "  \"author\": \"AbelBao\",\n"
                         << "  \"description\": \"Auto-linked directional thrust animations.\"\n"
                         << "}\n";
                rootJson.close();
            }

            WriteOARSubmodJson(folderRight, "Greatsword Thrust Right", 950000, 0);
            WriteOARSubmodJson(folderLeft,  "Greatsword Thrust Left",  950001, 1);

            bool linkedR = LinkAnimationFile(cfpaoRight, folderRight / "2hm_attackright.hkx");
            if (linkedR) {
                LinkAnimationFile(cfpaoRight, folderRight / "2hm_attackrightintro.hkx");
                LinkAnimationFile(cfpaoRight, folderRight / "2hm_attackleft.hkx");
                LinkAnimationFile(cfpaoRight, folderRight / "2hm_attackleftintro.hkx");
            }

            fs::path srcL = fs::exists(cfpaoLeft, ec) ? cfpaoLeft : cfpaoRight;
            bool linkedL = LinkAnimationFile(srcL, folderLeft / "2hm_attackright.hkx");
            if (linkedL) {
                LinkAnimationFile(srcL, folderLeft / "2hm_attackrightintro.hkx");
                LinkAnimationFile(srcL, folderLeft / "2hm_attackleft.hkx");
                LinkAnimationFile(srcL, folderLeft / "2hm_attackleftintro.hkx");
            }

            isCFPAOLinked = (linkedR || linkedL);
            logger::info("CFPAO direccional enlazado. Estado: {}", isCFPAOLinked);
        } else {
            isCFPAOLinked = false;
        }
    }
    void UpdateThrustGraphVars()
    {
        bool active = (isTriggerActive || isModifierHeld);
        int sideVal = preferLeftSide ? 1 : 0;

        if (auto player = RE::PlayerCharacter::GetSingleton()) {
            player->SetGraphVariableBool("bOneClickThrust", active);
            player->SetGraphVariableInt("iThrustLeft", sideVal);

            RE::BSAnimationGraphManagerPtr graphManager;
            if (player->GetAnimationGraphManager(graphManager) && graphManager) {
                for (auto& graph : graphManager->graphs) {
                    if (graph) {
                        graph->SetGraphVariableBool("bOneClickThrust", active);
                        graph->SetGraphVariableInt("iThrustLeft", sideVal);
                    }
                }
            }
        }
    }

    // Dispara el ataque normal tanto vía AttackBlockHandler como vía grafo de animación (1.ª y 3.ª persona)
    void FirePlayerNormalAttack(bool a_pressed, float a_heldSecs)
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;

        auto controls = RE::PlayerControls::GetSingleton();
        auto userEvents = RE::UserEvents::GetSingleton();
        if (controls && controls->attackBlockHandler && userEvents) {
            float val = a_pressed ? 1.0f : 0.0f;
            if (auto btn = RE::ButtonEvent::Create(RE::INPUT_DEVICE::kMouse, userEvents->rightAttack, 0, val, a_heldSecs)) {
                controls->attackBlockHandler->ProcessButton(btn, &controls->data);
            }
        }

        if (a_pressed) {
            player->NotifyAnimationGraph("attackStart");
        } else {
            player->NotifyAnimationGraph("attackRelease");
        }
    }

    void ExecuteThrust()
    {
        if (isTriggerActive || isMCOorBFCOInstalled) {
            return;
        }

        auto player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->IsWeaponDrawn()) {
            return;
        }

        if (!isCFPAOLinked) {
            player->SetGraphVariableInt("iSyncTurnState", 0);
            player->SetGraphVariableFloat("Direction", 0.0f);
            player->NotifyAnimationGraph("attackPowerStartForward");
            return;
        }

        isTriggerActive = true;
        UpdateThrustGraphVars();

        std::thread([]() {
            SKSE::GetTaskInterface()->AddTask([]() {
                FirePlayerNormalAttack(true, 0.0f);
            });

            std::this_thread::sleep_for(std::chrono::milliseconds(30));

            SKSE::GetTaskInterface()->AddTask([]() {
                FirePlayerNormalAttack(false, 0.03f);
            });

            std::this_thread::sleep_for(std::chrono::milliseconds(holdDurationMs));

            SKSE::GetTaskInterface()->AddTask([]() {
                isTriggerActive = false;
                UpdateThrustGraphVars();
            });
        }).detach();
    }

    bool __stdcall OnFrameworkInput(RE::InputEvent* a_event)
    {
        if (!a_event) {
            return false;
        }

        // Lee el movimiento lateral del ratón en tiempo real sin bloquear jamás la cámara
        if (auto mouse = a_event->AsMouseMoveEvent()) {
            if (mouse->mouseInputX < -3) {
                preferLeftSide = true;
                if (isModifierHeld) UpdateThrustGraphVars();
            } else if (mouse->mouseInputX > 3) {
                preferLeftSide = false;
                if (isModifierHeld) UpdateThrustGraphVars();
            }
            return false;
        }

        if (auto button = a_event->AsButtonEvent()) {
            uint32_t key = button->GetIDCode();
            if (button->GetDevice() == RE::INPUT_DEVICE::kMouse) {
                key += 256;
            }

            if (button->IsDown()) {
                lastDetectedKey = key;
            }

            if (RE::UI::GetSingleton()->GameIsPaused() || SKSEMenuFramework::IsAnyBlockingWindowOpened() || isMCOorBFCOInstalled) {
                return false;
            }

            // 1. Disparo en 1 solo clic
            if (triggerKeyCode > 0 && key == triggerKeyCode && button->IsDown()) {
                ExecuteThrust();
                return true;
            }

            // 2. Tecla modificadora opcional
            if (modifierKeyCode > 0 && key == modifierKeyCode) {
                if (button->IsDown()) {
                    isModifierHeld = true;
                    UpdateThrustGraphVars();
                } else if (button->IsUp()) {
                    isModifierHeld = false;
                    UpdateThrustGraphVars();
                }
            }
        }
        return false;
    }

    void __stdcall RenderMenu()
    {
        ImGuiMCP::Text("One-Click Thrust SKSE");
        ImGuiMCP::Text("CFPAO Auto-Link: %s | IDA: %s",
            isCFPAOLinked ? "Activo (Estocadas Izq/Der enlazadas)" : "No detectado (Modo Vanilla)",
            isIDAInstalled ? "Detectado" : "No detectado");
        ImGuiMCP::Text("Ultima tecla/boton detectado: %u | Lado actual: %s",
            lastDetectedKey, preferLeftSide ? "Izquierda" : "Derecha");
        ImGuiMCP::Separator();

        int tempTrigger = static_cast<int>(triggerKeyCode);
        if (ImGuiMCP::InputInt("Boton Estocada 1-Clic (0=Off, 259=M4, 260=M5)", &tempTrigger)) {
            if (tempTrigger >= 0) triggerKeyCode = static_cast<uint32_t>(tempTrigger);
        }

        int tempMod = static_cast<int>(modifierKeyCode);
        if (ImGuiMCP::InputInt("Tecla Modificadora Opcional (0=Off, 56=LAlt, 86=<)", &tempMod)) {
            if (tempMod >= 0) modifierKeyCode = static_cast<uint32_t>(tempMod);
        }

        ImGuiMCP::SliderInt("Retencion (ms)", &holdDurationMs, 50, 350);

        if (ImGuiMCP::Button("Guardar Configuracion")) {
            SaveSettings();
        }
        ImGuiMCP::TextDisabled("%s", statusMessage);
    }

    void OnSKSEMessage(SKSE::MessagingInterface::Message* a_msg)
    {
        if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
            isIDAInstalled = (GetModuleHandleA("IntuitiveDirectionalAttacks.dll") != nullptr);
            isMCOorBFCOInstalled = (GetModuleHandleA("Attack.dll") != nullptr) ||
                                   (GetModuleHandleA("BFCO.dll") != nullptr) ||
                                   (GetModuleHandleA("SkySA.dll") != nullptr);
            logger::info("OneClickThrust listo. CFPAO: {}, IDA: {}, MCO/BFCO: {}", isCFPAOLinked, isIDAInstalled, isMCOorBFCOInstalled);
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
        SKSEMenuFramework::AddInputEvent(OneClickThrust::OnFrameworkInput);
    }

    return true;
}

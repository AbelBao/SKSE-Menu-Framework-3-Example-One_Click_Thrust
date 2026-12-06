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
    inline uint32_t triggerKeyCode = 260;   // 260 = Mouse 5, 259 = Mouse 4
    inline uint32_t modifierKeyCode = 0;    // 0 = Off, 56 = LAlt, 86 = '<'
    inline uint32_t lastDetectedKey = 0;
    inline int holdDurationMs = 160;
    inline char statusMessage[256] = "Listo";

    inline bool isTriggerActive = false;
    inline bool isModifierHeld = false;
    inline bool isIDAInstalled = false;
    inline bool isCFPAOLinked = false;
    inline bool isMCOorBFCOInstalled = false;

    // Obtiene la carpeta real donde reside este .dll (ej. ...\mods\OneClickThrustSKSE\SKSE\Plugins)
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

    // Carpeta raíz del mod en MO2 (ej. ...\mods\OneClickThrustSKSE)
    std::filesystem::path GetModRootFolder()
    {
        std::filesystem::path dllDir = GetDllFolder();
        // Si estamos en ...\SKSE\Plugins, subimos dos niveles
        if (dllDir.filename() == "Plugins" && dllDir.parent_path().filename() == "SKSE") {
            return dllDir.parent_path().parent_path();
        }
        return dllDir;
    }

    std::string GetGameRootDir()
    {
        char exePath[MAX_PATH]{};
        GetModuleFileNameA(nullptr, exePath, MAX_PATH);
        std::filesystem::path p(exePath);
        return p.parent_path().string();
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
            logger::error("No se pudo guardar INI en {}", path);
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
            logger::info("Configuracion cargada desde {}", path);
        } else {
            // Crea el archivo .ini por defecto dentro de la carpeta del mod si no existe aún
            SaveSettings();
        }
    }

    bool LinkAnimationFile(const std::filesystem::path& a_sourceHkx, const std::filesystem::path& a_targetHkx)
    {
        std::error_code ec;
        if (!std::filesystem::exists(a_sourceHkx, ec)) {
            return false;
        }
        if (std::filesystem::exists(a_targetHkx, ec)) {
            std::filesystem::remove(a_targetHkx, ec);
        }

        std::filesystem::create_symlink(a_sourceHkx, a_targetHkx, ec);
        if (!ec) return true;

        if (CreateHardLinkA(a_targetHkx.string().c_str(), a_sourceHkx.string().c_str(), nullptr)) {
            return true;
        }

        std::filesystem::copy_file(a_sourceHkx, a_targetHkx, std::filesystem::copy_options::overwrite_existing, ec);
        return !ec;
    }

    void SetupAdaptiveOARSubmods()
    {
        namespace fs = std::filesystem;
        std::error_code ec;

        // Busca CFPAO en Data virtual (MO2 ya lo tiene montado en SKSEPluginLoad)
        fs::path dataOarBase = fs::path(GetGameRootDir()) / "Data" / "meshes" / "actors" / "character" / "_1stperson" / "animations" / "OpenAnimationReplacer";
        fs::path cfpaoRight = dataOarBase / "CFPAO" / "2hSwordTh" / "_variants_2hm_attackright" / "2hm_attackright.hkx";
        fs::path cfpaoLeft  = dataOarBase / "CFPAO" / "2hSwordTh" / "_variants_2hm_attackleft"  / "2hm_attackleft.hkx";

        // Crea la estructura OAR directamente dentro de tu propia carpeta de mod en MO2
        fs::path modOarRoot = GetModRootFolder() / "meshes" / "actors" / "character" / "_1stperson" / "animations" / "OpenAnimationReplacer" / "OneClickThrust";
        fs::path modSubFolder = modOarRoot / "GreatswordThrust";

        if (fs::exists(cfpaoRight, ec) || fs::exists(cfpaoLeft, ec)) {
            fs::create_directories(modSubFolder, ec);

            // 1. config.json raíz obligatorio para que OAR reconozca el mod
            std::ofstream rootJson(modOarRoot / "config.json");
            if (rootJson.is_open()) {
                rootJson << "{\n"
                         << "  \"name\": \"One-Click Thrust SKSE\",\n"
                         << "  \"author\": \"AbelBao\",\n"
                         << "  \"description\": \"Auto-linked thrust animations for One-Click Thrust.\"\n"
                         << "}\n";
                rootJson.close();
            }

            // 2. config.json del submod con la sintaxis oficial GraphVariable de OAR
                        std::ofstream subJson(modSubFolder / "config.json");
            if (subJson.is_open()) {
                subJson << "{\n"
                        << "  \"name\": \"Greatsword Thrust (Auto-CFPAO)\",\n"
                        << "  \"priority\": 950000,\n"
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
                        << "    }\n"
                        << "  ]\n"
                        << "}\n";
                subJson.close();
            }


            bool linkedR = LinkAnimationFile(cfpaoRight, modSubFolder / "2hm_attackright.hkx");
            bool linkedL = LinkAnimationFile(cfpaoLeft,  modSubFolder / "2hm_attackleft.hkx");

            if (linkedR) LinkAnimationFile(cfpaoRight, modSubFolder / "2hm_attackrightintro.hkx");
            if (linkedL) LinkAnimationFile(cfpaoLeft,  modSubFolder / "2hm_attackleftintro.hkx");

            isCFPAOLinked = (linkedR || linkedL);
            logger::info("CFPAO enlazado en {}. Estado: {}", modOarRoot.string(), isCFPAOLinked);
        } else {
            if (fs::exists(modOarRoot, ec)) {
                fs::remove_all(modOarRoot, ec);
            }
            isCFPAOLinked = false;
            logger::info("CFPAO no detectado. Usando modo Vanilla/Estandar.");
        }
    }
    void SetThrustGraphVar(bool a_active)
    {
        if (auto player = RE::PlayerCharacter::GetSingleton()) {
            player->SetGraphVariableBool("bOneClickThrust", a_active);

            RE::BSAnimationGraphManagerPtr graphManager;
            if (player->GetAnimationGraphManager(graphManager) && graphManager) {
                for (auto& graph : graphManager->graphs) {
                    if (graph) {
                        graph->SetGraphVariableBool("bOneClickThrust", a_active);
                    }
                }
            }
        }
    }

    void SendRealPlayerAttack(bool a_pressed, float a_heldSecs)
    {
        auto controls = RE::PlayerControls::GetSingleton();
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!controls || !controls->attackBlockHandler || !player) {
            return;
        }

        player->SetGraphVariableInt("iSyncTurnState", 0);
        player->SetGraphVariableFloat("Direction", 0.0f);

        float val = a_pressed ? 1.0f : 0.0f;
        if (auto btn = RE::ButtonEvent::Create(RE::INPUT_DEVICE::kMouse, "Right Attack/Block", 0, val, a_heldSecs)) {
            controls->attackBlockHandler->ProcessButton(btn, &controls->data);
        }
    }

    void ExecuteThrust()
    {
        if (isTriggerActive || isMCOorBFCOInstalled) {
            return;
        }

        if (!isCFPAOLinked) {
            if (auto player = RE::PlayerCharacter::GetSingleton()) {
                player->SetGraphVariableInt("iSyncTurnState", 0);
                player->SetGraphVariableFloat("Direction", 0.0f);
                player->NotifyAnimationGraph("attackPowerStartForward");
            }
            return;
        }

        isTriggerActive = true;
        SetThrustGraphVar(true);

        std::thread([]() {
            SKSE::GetTaskInterface()->AddTask([]() {
                SendRealPlayerAttack(true, 0.0f);
            });

            std::this_thread::sleep_for(std::chrono::milliseconds(30));

            SKSE::GetTaskInterface()->AddTask([]() {
                SendRealPlayerAttack(false, 0.03f);
            });

            std::this_thread::sleep_for(std::chrono::milliseconds(holdDurationMs));

            SKSE::GetTaskInterface()->AddTask([]() {
                isTriggerActive = false;
                SetThrustGraphVar(false);
            });
        }).detach();
    }

    bool __stdcall OnFrameworkInput(RE::InputEvent* a_event)
    {
        if (!a_event) {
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

            if (triggerKeyCode > 0 && key == triggerKeyCode && button->IsDown()) {
                if (auto player = RE::PlayerCharacter::GetSingleton(); player && player->IsWeaponDrawn()) {
                    ExecuteThrust();
                    return true;
                }
            }

            if (modifierKeyCode > 0 && key == modifierKeyCode) {
                if (button->IsDown()) {
                    isModifierHeld = true;
                    SetThrustGraphVar(true);
                } else if (button->IsUp()) {
                    isModifierHeld = false;
                    SetThrustGraphVar(false);
                }
            }
        }
        return false;
    }

    void __stdcall RenderMenu()
    {
        ImGuiMCP::Text("One-Click Thrust SKSE");
        ImGuiMCP::Text("CFPAO Auto-Link: %s | IDA: %s",
            isCFPAOLinked ? "Activo (Estocadas enlazadas)" : "No detectado (Modo Vanilla)",
            isIDAInstalled ? "Detectado" : "No detectado");
        ImGuiMCP::Text("Ultima tecla/boton detectado: %u", lastDetectedKey);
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

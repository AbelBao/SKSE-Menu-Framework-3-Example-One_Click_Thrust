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

    void SetupAdaptiveOARSubmods()
    {
        namespace fs = std::filesystem;
        std::error_code ec;

        fs::path dataOarBase = fs::path(GetGameRootDir()) / "Data" / "meshes" / "actors" / "character" / "_1stperson" / "animations" / "OpenAnimationReplacer";
        fs::path cfpaoRight = dataOarBase / "CFPAO" / "2hSwordTh" / "_variants_2hm_attackright" / "2hm_attackright.hkx";
        fs::path cfpaoLeft  = dataOarBase / "CFPAO" / "2hSwordTh" / "_variants_2hm_attackleft"  / "2hm_attackleft.hkx";

        fs::path modOarRoot = GetModRootFolder() / "meshes" / "actors" / "character" / "_1stperson" / "animations" / "OpenAnimationReplacer" / "OneClickThrust";
        fs::path modSubFolder = modOarRoot / "GreatswordThrust";

        if (fs::exists(modOarRoot, ec)) {
            fs::remove_all(modOarRoot, ec);
        }

        if (fs::exists(cfpaoRight, ec) || fs::exists(cfpaoLeft, ec)) {
            fs::create_directories(modSubFolder, ec);

            std::ofstream rootJson(modOarRoot / "config.json");
            if (rootJson.is_open()) {
                rootJson << "{\n"
                         << "  \"name\": \"One-Click Thrust SKSE\",\n"
                         << "  \"author\": \"AbelBao\",\n"
                         << "  \"description\": \"Auto-linked thrust animations.\"\n"
                         << "}\n";
                rootJson.close();
            }

            // Condición única validada en OAR: bOneClickThrust == 1.0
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
            if (linkedR) LinkAnimationFile(cfpaoRight, modSubFolder / "2hm_attackrightintro.hkx");

            bool linkedL = LinkAnimationFile(cfpaoLeft, modSubFolder / "2hm_attackleft.hkx");
            if (linkedL) LinkAnimationFile(cfpaoLeft, modSubFolder / "2hm_attackleftintro.hkx");

            isCFPAOLinked = (linkedR || linkedL);
            logger::info("CFPAO enlazado correctamente. Estado: {}", isCFPAOLinked);
        } else {
            isCFPAOLinked = false;
        }
    }
    void SetThrustActive(bool a_active)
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

    // Dispara el ataque usando el evento de control real de Skyrim (AttackBlockHandler + FirstPerson graph)
    void TriggerRealAttack()
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;

        // Fuerza dirección frontal y dispara el inicio de ataque en ambos grafos (1.ª y 3.ª persona)
        player->SetGraphVariableInt("iSyncTurnState", 0);
        player->SetGraphVariableFloat("Direction", 0.0f);
        player->NotifyAnimationGraph("attackStart");

        if (auto fp3D = player->GetFirstPerson3D()) {
            RE::BSAnimationGraphManagerPtr graphManager;
            if (player->GetAnimationGraphManager(graphManager) && graphManager) {
                for (auto& graph : graphManager->graphs) {
                    if (graph) {
                        graph->NotifyAnimationGraph("attackStart");
                    }
                }
            }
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
        SetThrustActive(true);
        TriggerRealAttack();

        std::thread([]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(holdDurationMs));
            SKSE::GetTaskInterface()->AddTask([]() {
                isTriggerActive = false;
                if (!isModifierHeld) {
                    SetThrustActive(false);
                }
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

            // 1. Disparo en 1 solo clic
            if (triggerKeyCode > 0 && key == triggerKeyCode && button->IsDown()) {
                ExecuteThrust();
                return true;
            }

            // 2. Tecla modificadora (ya validada que funciona con OAR)
            if (modifierKeyCode > 0 && key == modifierKeyCode) {
                if (button->IsDown()) {
                    isModifierHeld = true;
                    SetThrustActive(true);
                } else if (button->IsUp()) {
                    isModifierHeld = false;
                    if (!isTriggerActive) {
                        SetThrustActive(false);
                    }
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

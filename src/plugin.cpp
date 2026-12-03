#include "PCH.h"
#include "Plugin.h"
#include "SKSEMenuFramework.h"

#include <Windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <chrono>

namespace OneClickThrust
{
    inline uint32_t triggerKeyCode = 260;   // 260 = Mouse 5 (Lateral adelante), 259 = Mouse 4
    inline uint32_t modifierKeyCode = 0;    // 0 = Off, 56 = LAlt, 86 = '<'
    inline uint32_t lastDetectedKey = 0;
    inline int holdDurationMs = 160;
    inline char statusMessage[128] = "Listo";

    inline bool isTriggerActive = false;
    inline bool isModifierHeld = false;
    inline bool isIDAInstalled = false;
    inline bool isMCOorBFCOInstalled = false;

    // Obtiene la ruta absoluta real a Data\SKSE\Plugins\OneClickThrust.ini (100% compatible con MO2 USVFS)
    std::string GetIniFullPath()
    {
        char exePath[MAX_PATH]{};
        GetModuleFileNameA(nullptr, exePath, MAX_PATH);
        std::string dir(exePath);
        size_t pos = dir.find_last_of("\\/");
        if (pos != std::string::npos) {
            dir = dir.substr(0, pos);
        }
        return dir + "\\Data\\SKSE\\Plugins\\OneClickThrust.ini";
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
        }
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
            logger::error("No se pudo abrir {} para escritura", path);
        }
    }

    // Dispara el ataque real a través de AttackBlockHandler de PlayerControls
    void SendRealPlayerAttack(bool a_pressed, float a_heldSecs)
    {
        auto controls = RE::PlayerControls::GetSingleton();
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!controls || !controls->attackBlockHandler || !player) {
            return;
        }

        // Fuerza dirección frontal (0.0) en el motor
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

        isTriggerActive = true;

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
            });
        }).detach();
    }

    // Hook de entrada directo a través de SKSEMenuFramework (garantizado que recibe teclado y ratón)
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

            // Si hay algún menú abierto, no disparar ataques
            if (RE::UI::GetSingleton()->GameIsPaused() || SKSEMenuFramework::IsAnyBlockingWindowOpened() || isMCOorBFCOInstalled) {
                return false;
            }

            // 1. Disparo en 1 solo clic
            if (triggerKeyCode > 0 && key == triggerKeyCode && button->IsDown()) {
                if (auto player = RE::PlayerCharacter::GetSingleton(); player && player->IsWeaponDrawn()) {
                    ExecuteThrust();
                    return true; // Consume el botón para que no dispare otras acciones
                }
            }

            // 2. Tecla modificadora opcional
            if (modifierKeyCode > 0 && key == modifierKeyCode) {
                if (button->IsDown()) {
                    isModifierHeld = true;
                    if (auto player = RE::PlayerCharacter::GetSingleton()) {
                        player->SetGraphVariableFloat("Direction", 0.0f);
                    }
                } else if (button->IsUp()) {
                    isModifierHeld = false;
                }
            }
        }
        return false;
    }

    void __stdcall RenderMenu()
    {
        ImGuiMCP::Text("One-Click Thrust SKSE");
        ImGuiMCP::Text("IDA: %s | MCO/BFCO: %s",
            isIDAInstalled ? "Detectado" : "No detectado",
            isMCOorBFCOInstalled ? "Detectado (Pausado)" : "No detectado");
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
            logger::info("OneClickThrust cargado. IDA: {}, MCO/BFCO: {}", isIDAInstalled, isMCOorBFCOInstalled);
        }
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SKSE::Init(a_skse);
    SetupLog();
    OneClickThrust::LoadSettings();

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

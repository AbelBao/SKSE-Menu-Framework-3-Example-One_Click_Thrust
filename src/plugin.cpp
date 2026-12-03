#include "PCH.h"
#include "Plugin.h"
#include "SKSEMenuFramework.h"

#include <Windows.h>
#include <fstream>
#include <filesystem>
#include <thread>
#include <chrono>

namespace OneClickThrust
{
    inline uint32_t triggerKeyCode = 260;   // Botón disparo directo 1-clic (260 = Mouse 5, 259 = Mouse 4)
    inline uint32_t modifierKeyCode = 0;    // Tecla modificadora opcional (0 = Off, 56 = LAlt, 86 = '<')
    inline uint32_t lastDetectedKey = 0;    // Muestra en vivo en el menú el último código pulsado
    inline int holdDurationMs = 160;

    inline bool isTriggerActive = false;
    inline bool isModifierHeld = false;
    inline bool isIDAInstalled = false;
    inline bool isMCOorBFCOInstalled = false;

    inline const char* iniPath = "Data/SKSE/Plugins/OneClickThrust.ini";

    void LoadSettings()
    {
        if (std::filesystem::exists(iniPath)) {
            std::ifstream file(iniPath);
            std::string line;
            while (std::getline(file, line)) {
                try {
                    if (line.rfind("TriggerKeyCode=", 0) == 0) {
                        triggerKeyCode = static_cast<uint32_t>(std::stoul(line.substr(15)));
                    } else if (line.rfind("ModifierKeyCode=", 0) == 0) {
                        modifierKeyCode = static_cast<uint32_t>(std::stoul(line.substr(16)));
                    } else if (line.rfind("HoldDurationMs=", 0) == 0) {
                        holdDurationMs = std::stoi(line.substr(15));
                    }
                } catch (...) {}
            }
        }
    }

    void SaveSettings()
    {
        std::filesystem::create_directories("Data/SKSE/Plugins");
        std::ofstream file(iniPath);
        if (file.is_open()) {
            file << "[Settings]\n";
            file << "TriggerKeyCode=" << triggerKeyCode << "\n";
            file << "ModifierKeyCode=" << modifierKeyCode << "\n";
            file << "HoldDurationMs=" << holdDurationMs << "\n";
        }
    }

    // Dispara el ataque normal directamente en el grafo de animación de 1.ª y 3.ª persona
    void FireEngineAttack(RE::PlayerCharacter* a_player)
    {
        if (!a_player) return;

        // Fuerza dirección frontal (0.0) para que OAR (CFPAO/HEMA) o Vanilla usen la animación frontal/estocada
        a_player->SetGraphVariableInt("iSyncTurnState", 0);
        a_player->SetGraphVariableFloat("Direction", 0.0f);

        // Envía la orden directa de inicio de ataque normal al motor
        a_player->NotifyAnimationGraph("attackStart");

        // Encola el cierre de pulsación de ataque (attackRelease) tras 30 ms para evitar que cargue un Power Attack
        std::thread([]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            SKSE::GetTaskInterface()->AddTask([]() {
                if (auto p = RE::PlayerCharacter::GetSingleton()) {
                    p->NotifyAnimationGraph("attackRelease");
                }
            });
        }).detach();
    }

    void TriggerThrust(RE::PlayerCharacter* a_player)
    {
        if (!a_player || isTriggerActive || isMCOorBFCOInstalled) {
            return;
        }

        isTriggerActive = true;
        FireEngineAttack(a_player);

        std::thread([]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(holdDurationMs));
            SKSE::GetTaskInterface()->AddTask([]() {
                isTriggerActive = false;
            });
        }).detach();
    }

    class InputEventHandler : public RE::BSTEventSink<RE::InputEvent*>
    {
    public:
        static InputEventHandler* GetSingleton()
        {
            static InputEventHandler singleton;
            return &singleton;
        }

        RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
        {
            if (!a_event) {
                return RE::BSEventNotifyControl::kContinue;
            }

            for (auto event = *a_event; event; event = event->next) {
                if (auto button = event->AsButtonEvent()) {
                    uint32_t key = button->GetIDCode();
                    if (button->GetDevice() == RE::INPUT_DEVICE::kMouse) {
                        key += 256;
                    }

                    if (button->IsDown()) {
                        lastDetectedKey = key;
                    }

                    // No ejecutar ataques mientras hay menús abiertos
                    if (RE::UI::GetSingleton()->GameIsPaused() || isMCOorBFCOInstalled) {
                        continue;
                    }

                    // 1. Botón dedicado de estocada en 1 clic
                    if (triggerKeyCode > 0 && key == triggerKeyCode && button->IsDown()) {
                        if (auto player = RE::PlayerCharacter::GetSingleton(); player && player->IsWeaponDrawn()) {
                            TriggerThrust(player);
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
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    void __stdcall RenderMenu()
    {
        ImGuiMCP::Text("One-Click Thrust SKSE");
        ImGuiMCP::Text("IDA: %s | MCO/BFCO: %s",
            isIDAInstalled ? "Detectado" : "No detectado",
            isMCOorBFCOInstalled ? "Detectado (Pausado)" : "No detectado");
        ImGuiMCP::Text("Ultimo codigo de tecla/boton detectado: %u", lastDetectedKey);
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
    }

    void OnSKSEMessage(SKSE::MessagingInterface::Message* a_msg)
    {
        if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
            isIDAInstalled = (GetModuleHandleA("IntuitiveDirectionalAttacks.dll") != nullptr);
            isMCOorBFCOInstalled = (GetModuleHandleA("Attack.dll") != nullptr) ||
                                   (GetModuleHandleA("BFCO.dll") != nullptr) ||
                                   (GetModuleHandleA("SkySA.dll") != nullptr);
            logger::info("OneClickThrust cargado. IDA: {}, MCO/BFCO: {}", isIDAInstalled, isMCOorBFCOInstalled);
        } else if (a_msg->type == SKSE::MessagingInterface::kInputLoaded) {
            if (auto input = RE::BSInputDeviceManager::GetSingleton()) {
                input->AddEventSink(InputEventHandler::GetSingleton());
            }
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
    }

    return true;
}

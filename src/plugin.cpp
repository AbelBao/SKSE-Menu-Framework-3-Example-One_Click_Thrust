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
    inline int holdDurationMs = 160;        // Retención en ms para que IDA complete su Arming Delay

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

    // Inyecta pulsación nativa de Clic Izquierdo en el bus de SKSE
    void InjectMouseAttack(bool a_pressed, float a_heldSecs)
    {
        if (auto inputMgr = RE::BSInputDeviceManager::GetSingleton()) {
            float val = a_pressed ? 1.0f : 0.0f;
            if (auto btn = RE::ButtonEvent::Create(RE::INPUT_DEVICE::kMouse, "Right Attack/Block", 0, val, a_heldSecs)) {
                RE::InputEvent* ptr = btn;
                inputMgr->SendEvent(&ptr);
            }
        }
    }

    // Dispara directamente la estocada usando las animaciones ya cargadas en el juego (CFPAO / IDA / Vanilla)
    void TriggerThrust(RE::PlayerCharacter* a_player)
    {
        if (!a_player || isTriggerActive || isMCOorBFCOInstalled) {
            return;
        }

        // Fuerza orientación frontal (0.0) en el motor para que OAR (CFPAO/HEMA) o Vanilla
        // seleccionen su animación de estocada/ataque frontal ya cargada en memoria
        a_player->SetGraphVariableInt("iSyncTurnState", 0);
        a_player->SetGraphVariableFloat("Direction", 0.0f);

        if (isIDAInstalled) {
            // Con IDA: inyecta el ataque normal para que IDA lea su propia dirección (izq/der)
            // y dispare la estocada asignada en el perfil del usuario
            isTriggerActive = true;
            std::thread([]() {
                SKSE::GetTaskInterface()->AddTask([]() {
                    InjectMouseAttack(true, 0.0f);
                });

                std::this_thread::sleep_for(std::chrono::milliseconds(25));

                SKSE::GetTaskInterface()->AddTask([]() {
                    InjectMouseAttack(false, 0.025f);
                });

                std::this_thread::sleep_for(std::chrono::milliseconds(holdDurationMs));

                SKSE::GetTaskInterface()->AddTask([]() {
                    isTriggerActive = false;
                });
            }).detach();
        } else {
            // Sin IDA (CFPAO, HEMA o Vanilla puro): dispara el evento frontal nativo
            // que OAR o el motor base resuelven automáticamente sin archivos externos
            a_player->NotifyAnimationGraph("attackPowerStartForward");
        }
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
            if (!a_event || RE::UI::GetSingleton()->GameIsPaused() || isMCOorBFCOInstalled) {
                return RE::BSEventNotifyControl::kContinue;
            }

            for (auto event = *a_event; event; event = event->next) {
                if (auto button = event->AsButtonEvent()) {
                    uint32_t key = button->GetIDCode();
                    if (button->GetDevice() == RE::INPUT_DEVICE::kMouse) {
                        key += 256;
                    }

                    // Botón dedicado de estocada en 1 clic
                    if (triggerKeyCode > 0 && key == triggerKeyCode && button->IsDown()) {
                        if (auto player = RE::PlayerCharacter::GetSingleton(); player && player->IsWeaponDrawn()) {
                            TriggerThrust(player);
                        }
                    }

                    // Tecla modificadora opcional: mientras se mantiene pulsada, fuerza dirección frontal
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
        ImGuiMCP::Text("One-Click Thrust SKSE (100%% Autonomo)");
        ImGuiMCP::Text("IDA: %s | MCO/BFCO: %s",
            isIDAInstalled ? "Detectado (Soporte direccional activo)" : "No detectado (Modo CFPAO/Vanilla)",
            isMCOorBFCOInstalled ? "Detectado (Plugin pausado)" : "No detectado");
        ImGuiMCP::Separator();

        int tempTrigger = static_cast<int>(triggerKeyCode);
        if (ImGuiMCP::InputInt("Boton Estocada 1-Clic (0=Off, 259=M4, 260=M5)", &tempTrigger)) {
            if (tempTrigger >= 0) triggerKeyCode = static_cast<uint32_t>(tempTrigger);
        }

        int tempMod = static_cast<int>(modifierKeyCode);
        if (ImGuiMCP::InputInt("Tecla Modificadora Opcional (0=Off, 56=LAlt, 86=<)", &tempMod)) {
            if (tempMod >= 0) modifierKeyCode = static_cast<uint32_t>(tempMod);
        }

        ImGuiMCP::SliderInt("Retencion IDA (ms)", &holdDurationMs, 50, 350);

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

// =============================================================================
//  Spectra Grid - standalone application
//  The same as JUCE's standard standalone wrapper, plus two things:
//   * started with --sg-scan it is the crash-proof plugin scanner helper (examines one plugin file,
//     writes what it found, exits - see PluginHost::runScannerChild);
//   * a normal start records where the app lives, so the plugin inside a DAW can find the helper.
//  Needs JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1 (set in the .jucer); without it JUCE's default app is used.
// =============================================================================
#include <JuceHeader.h>

#if JucePlugin_Build_Standalone && JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP
#include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#include "HostedPlugin.h"
#include "../UI/Theme.h"
#if !SG_EMBEDDED_PATCH
#include "../UI/AutomatedQA.h"
#include "PluginProcessor.h"
#endif

namespace sgapp
{
using namespace juce;

// Explicitly intercept the native title-bar close action before JUCE's default
// StandaloneFilterWindow handler can terminate the application.
class OpenGridStandaloneWindow final : public StandaloneFilterWindow
{
public:
    using StandaloneFilterWindow::StandaloneFilterWindow;
    void closeButtonPressed() override
    {
       #if !SG_EMBEDDED_PATCH
        if (auto* app = JUCEApplicationBase::getInstance())
            app->systemRequestedQuit();
       #else
        StandaloneFilterWindow::closeButtonPressed();
       #endif
    }
};

class SpectraStandaloneApp final : public JUCEApplication
{
public:
    SpectraStandaloneApp()
    {
        PropertiesFile::Options options;
        options.applicationName     = CharPointer_UTF8 (JucePlugin_Name);
        options.filenameSuffix      = ".settings";
        options.osxLibrarySubFolder = "Application Support";
       #if JUCE_LINUX || JUCE_BSD
        options.folderName          = "~/.config";
       #else
        options.folderName          = "";
       #endif
        appProperties.setStorageParameters (options);
    }

    const String getApplicationName() override           { return CharPointer_UTF8 (JucePlugin_Name); }
    const String getApplicationVersion() override        { return JucePlugin_VersionString; }
    bool moreThanOneInstanceAllowed() override           { return true; }
    void anotherInstanceStarted (const String&) override {}

    std::unique_ptr<StandalonePluginHolder> createPluginHolder()
    {
       #if JucePlugin_IsSynth
        // Synth standalone builds do not consume live audio input, so the wrapper
        // can leave the input device disabled and avoid JUCE's feedback warning.
        constexpr StandalonePluginHolder::PluginInOuts channels[] { { 0, 2 } };
        const Array<StandalonePluginHolder::PluginInOuts> channelConfig (channels, numElementsInArray (channels));
       #elif defined (JucePlugin_PreferredChannelConfigurations)
        constexpr StandalonePluginHolder::PluginInOuts channels[] { JucePlugin_PreferredChannelConfigurations };
        const Array<StandalonePluginHolder::PluginInOuts> channelConfig (channels, numElementsInArray (channels));
       #else
        const Array<StandalonePluginHolder::PluginInOuts> channelConfig;
       #endif
        return std::make_unique<StandalonePluginHolder> (appProperties.getUserSettings(), false, String{}, nullptr, channelConfig, false);
    }

    void initialise (const String& commandLine) override
    {
       #if !SG_EMBEDDED_PATCH
        if (getCommandLineParameterArray().contains("--sg-qa"))
        {
            // Register the same production modules without opening a device or window.
            SpectraGridProcessor processor;
            setApplicationReturnValue(sgui::AutomatedQA::runChild(getCommandLineParameterArray(), processor));
            quit(); return;
        }
       #endif
        if (sghost::PluginHost::isScannerCommandLine (commandLine))
        {
            // scanner helper: no window, no audio device - examine one plugin and quit
            setApplicationReturnValue (sghost::PluginHost::runScannerChild (getCommandLineParameterArray()));
            quit();
            return;
        }
        sghost::PluginHost::recordScannerExecutable (File::getSpecialLocation (File::currentExecutableFile));
        if (Desktop::getInstance().getDisplays().displays.isEmpty()) { pluginHolder = createPluginHolder(); return; }
        mainWindow = std::make_unique<OpenGridStandaloneWindow> (getApplicationName(),
                                                               sgui::col::bg,
                                                               createPluginHolder());
        mainWindow->setVisible (true);
    }

    void shutdown() override
    {
        // Hide the native window before JUCE clears its editor and exposes the background.
        if (mainWindow != nullptr)
            mainWindow->setVisible (false);
        pluginHolder = nullptr;
        mainWindow = nullptr;
        appProperties.saveIfNeeded();
    }

    void systemRequestedQuit() override
    {
       #if !SG_EMBEDDED_PATCH
        if (mainWindow != nullptr && !quitConfirmed)
        {
            if (quitPromptOpen) return;
            quitPromptOpen = true;
            auto* dialog = new AlertWindow ("Quit Open Grid", "Do you want to quit Open Grid?",
                                            MessageBoxIconType::NoIcon, mainWindow.get());
            dialog->addButton ("Yes", 1);
            dialog->addButton ("No", 0, KeyPress (KeyPress::escapeKey), KeyPress (KeyPress::returnKey));
            if (auto* yes = dialog->getButton ("Yes"))
            {
                yes->setColour (TextButton::buttonColourId, Colour (0xffb83240));
                yes->setColour (TextButton::textColourOffId, Colours::white);
            }
            if (auto* no = dialog->getButton ("No"))
            {
                no->setColour (TextButton::buttonColourId, Colour (0xff21864c));
                no->setColour (TextButton::textColourOffId, Colours::white);
            }
            dialog->enterModalState (true, ModalCallbackFunction::create ([] (int result)
            {
                if (auto* app = dynamic_cast<SpectraStandaloneApp*> (JUCEApplicationBase::getInstance()))
                {
                    app->quitPromptOpen = false;
                    if (result == 1)
                    {
                        app->quitConfirmed = true;
                        // Allow the confirmation modal to finish before cancelling other modals.
                        MessageManager::callAsync ([]
                        {
                            if (auto* current = JUCEApplicationBase::getInstance())
                                current->systemRequestedQuit();
                        });
                    }
                }
            }), true);
            if (auto* no = dialog->getButton ("No")) no->grabKeyboardFocus();
            return;
        }
       #endif
        if (pluginHolder != nullptr) pluginHolder->savePluginState();
        if (mainWindow != nullptr) mainWindow->pluginHolder->savePluginState();
        if (ModalComponentManager::getInstance()->cancelAllModalComponents())
            Timer::callAfterDelay (100, [] { if (auto app = JUCEApplicationBase::getInstance()) app->systemRequestedQuit(); });
        else
            quit();
    }

private:
   #if !SG_EMBEDDED_PATCH
    bool quitPromptOpen = false;
    bool quitConfirmed = false;
   #endif
    ApplicationProperties appProperties;
    std::unique_ptr<StandaloneFilterWindow> mainWindow;
    std::unique_ptr<StandalonePluginHolder> pluginHolder;
};
} // namespace sgapp

juce::JUCEApplicationBase* juce_CreateApplication() { return new sgapp::SpectraStandaloneApp(); }
#endif

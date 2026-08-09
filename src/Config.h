#pragma once

#include "Log.h"

#include <windows.h>
#include <string>
#include <vector>

namespace dldt
{
    // everything from DiscordPresence.ini. defaults here = what ends up in a fresh ini
    struct Config
    {
        bool enabled = true;
        DWORD pollMilliseconds = 5000;
        std::string clientId = "1518223979880382618";

        std::string largeImage = "logo";
        std::string largeText = "Dying Light Developer Tools";
        std::string smallImage = "ineditor";
        std::string smallText = "In Editor";
        std::string compilingImage = "ineditor";
        std::string compilingText = "Compiling...";
        std::string inGameImage = "playing";
        std::string inGameText = "In Game";

        std::string stateEditing = "Editing";
        std::string stateIdle = "Selecting Map";
        std::string stateCompiling = "Compiling...";
        std::string stateInGame = "In Game";
        std::string waitingDetails = "Initializing ChromEd...";
        std::string mainMenuDetails = "Main Menu";

        bool fileNameOnly = true;
        bool detectCompiler = true;
        bool detectPlayer = true;
        std::vector<std::wstring> compilerProcesses; // lowercase exe names, defaults are in Config() (Config.cpp)
        std::vector<std::wstring> playerProcesses;

        bool verifyDiscordProcess = true;
        std::vector<std::wstring> discordProcesses;

        log::Level logLevel = log::Level::Info;

        Config();
    };

    std::wstring ConfigPath();

    // reads the ini (utf-8, utf-8 bom, utf-16 le or old ansi files).
    // writes a default one with comments if its missing
    Config LoadConfig();

}

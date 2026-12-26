@echo off
rem Arrete et desinstalle le service Windows du serveur relais Stunt Car Racer.
rem Windows demande l autorisation d administrateur : acceptez.
"%~dp0scr_relay.exe" --desinstaller-service

@echo off
rem Installe le serveur relais Stunt Car Racer comme service Windows (demarrage automatique).
rem Windows demande l autorisation d administrateur : acceptez.
"%~dp0scr_relay.exe" --installer-service

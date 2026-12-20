@echo off
rem Startup hook: run the GPU A/B lab, it reboots to TWRP when finished.
if exist C:\gpu\lab\done.txt del C:\gpu\lab\done.txt
powershell -NoProfile -ExecutionPolicy Bypass -File C:\gpu\gpuLab.ps1

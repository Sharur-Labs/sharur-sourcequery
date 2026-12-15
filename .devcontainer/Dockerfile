FROM mcr.microsoft.com/devcontainers/base:3-ubuntu24.04

RUN apt-get update \
    && apt-get install -y --no-install-recommends build-essential libsqlite3-dev \
    && rm -rf /var/lib/apt/lists/*

"""Общий корень данных, независимо от расположения модулей."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

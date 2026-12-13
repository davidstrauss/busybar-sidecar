"""Power settings API client and request/response models."""

from pydantic import BaseModel, Field

from .base import BaseAPI
from .system import ResultResponse


class ChargingSettings(BaseModel):
    """Charge limit in percent (50..100) and the one-time full charge override."""

    charge_limit: int | None = Field(default=None, strict=True, ge=50, le=100)
    charge_full_once: bool | None = Field(default=None, strict=True)


class PowerAPI(BaseAPI):
    """Read and update charging settings."""

    def get_charging(self) -> ChargingSettings:
        return self.get("/api/power/charging", ChargingSettings)

    def set_charging(self, settings: ChargingSettings) -> ResultResponse:
        return self.post(
            "/api/power/charging",
            ResultResponse,
            json=settings.model_dump(exclude_none=True),
        )

"""Charging settings API checks with restoration after every test."""

import allure
import pytest

from clients.api import ChargingSettings, PowerAPI


CHARGING_ENDPOINT = "/api/power/charging"
CHARGE_LIMIT_TEST_PERCENT = 80

pytestmark = [
    pytest.mark.frontend,
    pytest.mark.api,
    pytest.mark.bsb_metadata(
        suite="Contract",
        level="Component",
        intent="Product",
        interfaces=("Device API",),
        transports=("LAN REST",),
    ),
    allure.epic("BusyBar & Local Control"),
    allure.feature("Device HTTP API"),
    allure.story("Power management"),
]


@pytest.fixture
def power_api(api_factory):
    return api_factory(PowerAPI)


@pytest.fixture(autouse=True)
def charge_limit_guard(power_api):
    with allure.step("Read the original charge limit"):
        original = power_api.get_charging()
    try:
        yield original
    finally:
        with allure.step("Restore and verify the original charge limit"):
            result = power_api.set_charging(
                ChargingSettings(charge_limit=original.charge_limit)
            )
            assert result.result == "OK", f"Restoring settings returned {result}"
            restored = power_api.get_charging()
            assert restored.charge_limit == original.charge_limit


@allure.title("Charging settings can be read without changing them")
def test_get_charging_settings(power_api, charge_limit_guard):
    first = power_api.get_charging()
    second = power_api.get_charging()
    assert first == second == charge_limit_guard


@allure.title("Charge limit round-trips at and near the allowed boundaries")
@pytest.mark.parametrize("charge_limit", [50, 51, CHARGE_LIMIT_TEST_PERCENT, 99, 100])
def test_charge_limit_round_trip(power_api, charge_limit):
    result = power_api.set_charging(ChargingSettings(charge_limit=charge_limit))
    assert result.result == "OK", f"Setting {charge_limit} returned {result}"
    assert power_api.get_charging().charge_limit == charge_limit


@allure.title("Cancelling the one-time full charge override is always accepted")
def test_cancel_full_once(power_api):
    result = power_api.set_charging(ChargingSettings(charge_full_once=False))
    assert result.result == "OK", f"Cancelling the override returned {result}"
    assert power_api.get_charging().charge_full_once is False


@allure.title("Changing the charge limit cancels the one-time full charge override")
def test_limit_change_cancels_full_once(power_api):
    power_api.set_charging(ChargingSettings(charge_limit=CHARGE_LIMIT_TEST_PERCENT))
    assert power_api.get_charging().charge_full_once is False


@allure.title("Invalid charging settings are rejected without changing the limit")
@pytest.mark.parametrize(
    "payload",
    [
        pytest.param({}, id="empty"),
        pytest.param({"charge_limit": None}, id="null-limit"),
        pytest.param({"charge_limit": True}, id="true-limit"),
        pytest.param({"charge_limit": "80"}, id="string-limit"),
        pytest.param({"charge_limit": []}, id="array-limit"),
        pytest.param({"charge_limit": {}}, id="object-limit"),
        pytest.param({"charge_limit": -1}, id="negative-limit"),
        pytest.param({"charge_limit": 0}, id="zero-limit"),
        pytest.param({"charge_limit": 49}, id="below-minimum"),
        pytest.param({"charge_limit": 80.5}, id="fraction"),
        pytest.param({"charge_limit": 101}, id="above-maximum"),
        pytest.param({"charge_full_once": "yes"}, id="string-full-once"),
        pytest.param({"charge_full_once": 1}, id="number-full-once"),
        pytest.param({"charge_limit": 80, "extra": 1}, id="unknown-property"),
    ],
)
def test_invalid_charging_settings(power_api, web_session, web_base_url, payload):
    power_api.set_charging(ChargingSettings(charge_limit=CHARGE_LIMIT_TEST_PERCENT))

    response = web_session.post(f"{web_base_url}{CHARGING_ENDPOINT}", json=payload)

    assert response.status_code == 400, f"{payload!r}: {response.status_code} {response.text}"
    assert power_api.get_charging().charge_limit == CHARGE_LIMIT_TEST_PERCENT

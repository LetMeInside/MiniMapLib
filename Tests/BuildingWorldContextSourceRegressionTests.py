"""Protect Building reuse of the shared private world context lifecycle."""

from pathlib import Path
import unittest


WORKSPACE_ROOT = Path(__file__).resolve().parents[3]
LIBRARY_SOLUTION = WORKSPACE_ROOT / "MiniMapLib" / "Solution"
BUILDING_ADAPTER = (
    LIBRARY_SOLUTION
    / "Adapters"
    / "Unreal"
    / "Building"
    / "UnrealBuildingCaptureAdapter.cpp"
).read_text(encoding="utf-8-sig")
PRIVATE_WORLD_ADAPTER = (
    LIBRARY_SOLUTION
    / "Adapters"
    / "Unreal"
    / "PrivateWorld"
    / "UnrealPrivateWorldAdapter.cpp"
).read_text(encoding="utf-8-sig")


def function_body(source, signature):
    """Returns one production function body by matching its braces."""
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening : index + 1]
    raise AssertionError(f"Unclosed production function: {signature}")


class BuildingWorldContextSourceRegressionTests(unittest.TestCase):
    """Checks exact world association and paired Building retirement order."""

    def test_both_spawn_operations_preserve_xyzw_rotation_translation_and_scale(self):
        operations = (
            "void* UnrealBuildingCaptureAdapter::BeginDeferredActorSpawn(",
            "void* UnrealBuildingCaptureAdapter::FinishActorSpawning(",
        )
        quaternion_values = (
            (0.0, 0.0, 0.0, 1.0),
            (0.1825741858, 0.3651483717, 0.5477225575, 0.7302967433),
        )
        for signature in operations:
            with self.subTest(operation=signature):
                body = function_body(BUILDING_ADAPTER, signature)
                constructor = body.split("FQuat(", 1)[1].split("),", 1)[0]
                component_indices = tuple(
                    int(component.rsplit("[", 1)[1][:-1])
                    for component in constructor.split(", ")
                )

                self.assertEqual(component_indices, (0, 1, 2, 3))
                self.assertIn("FVector(transform.Location[0], transform.Location[1], transform.Location[2])", body)
                self.assertIn("FVector(transform.Scale[0], transform.Scale[1], transform.Scale[2])", body)

                for quaternion in quaternion_values:
                    converted = tuple(quaternion[index] for index in component_indices)
                    self.assertEqual(converted, quaternion)

    def test_building_associates_context_before_shared_world_initialization(self):
        building_initialize = function_body(
            BUILDING_ADAPTER,
            "void UnrealBuildingCaptureAdapter::InitializeWorld(",
        )
        shared_initialize = function_body(
            PRIVATE_WORLD_ADAPTER,
            "void UnrealPrivateWorldAdapter::InitializeWorld(",
        )
        self.assertIn("UnrealPrivateWorldAdapter::InitializeWorld(state,", building_initialize)
        self.assertIn("AssociateStreamingWorldContext(world)", shared_initialize)
        self.assertLess(
            shared_initialize.index("AssociateStreamingWorldContext(world)"),
            shared_initialize.index("nativeWorld->InitWorld(values)"),
        )

    def test_context_creation_is_exact_world_and_non_ticking(self):
        associate = function_body(
            PRIVATE_WORLD_ADAPTER,
            "void UnrealPrivateWorldAdapter::AssociateStreamingWorldContext(",
        )
        self.assertIn("nativeWorld->WorldType != EWorldType::GamePreview", associate)
        self.assertIn("GEngine->CreateNewWorldContext(EWorldType::GamePreview)", associate)
        self.assertIn("worldContext.SetCurrentWorld(nativeWorld)", associate)
        self.assertIn("GetWorldContextFromWorld(nativeWorld) != &worldContext", associate)
        self.assertIn("nativeWorld->SetShouldTick(false)", associate)

    def test_building_cleans_world_before_retiring_context(self):
        cleanup = function_body(
            BUILDING_ADAPTER,
            "void UnrealBuildingCaptureAdapter::CleanupWorld(",
        )
        self.assertIn("specialization.RetireWorldManagers", cleanup)
        self.assertLess(
            cleanup.index("specialization.RetireWorldManagers"),
            cleanup.index("nativeWorld->CleanupWorld("),
        )
        self.assertLess(
            cleanup.index("nativeWorld->CleanupWorld("),
            cleanup.index("UnrealPrivateWorldAdapter::RetireWorldContext(nullptr,"),
        )
        self.assertIn("contextAvailable = %u", cleanup)

    def test_context_retirement_destroys_only_after_exact_world_validation(self):
        retire = function_body(
            PRIVATE_WORLD_ADAPTER,
            "void UnrealPrivateWorldAdapter::RetireWorldContext(",
        )
        self.assertIn("nativeWorld->WorldType != EWorldType::GamePreview", retire)
        self.assertIn("GEngine->DestroyWorldContext(nativeWorld)", retire)
        self.assertIn("GetWorldContextFromWorld(nativeWorld)", retire)
        self.assertIn("contextAvailable = false", retire)

    def test_building_context_correction_does_not_initialize_actors(self):
        self.assertNotIn("InitializeActorsForPlay", BUILDING_ADAPTER)
        self.assertNotIn("OnWorldInitializedActors.Broadcast", BUILDING_ADAPTER)


if __name__ == "__main__":
    unittest.main()


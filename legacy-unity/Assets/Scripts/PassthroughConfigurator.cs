// Passthrough Configurator - Switches between passthrough (mixed reality) and VR.
// On Android XR the OpenXR environment blend mode follows AR Foundation's camera
// subsystem: ARCameraManager enabled = AlphaBlend, disabled = Opaque.
// Requires the "Android XR: AR Session" and "Android XR: AR Camera" OpenXR features.

using UnityEngine;
using UnityEngine.XR.ARFoundation;

namespace NDIViewer
{
    /// <summary>
    /// Attach to the XR camera. Needs an ARSession in the scene (created by SceneBootstrapper).
    /// </summary>
    [RequireComponent(typeof(Camera))]
    public class PassthroughConfigurator : MonoBehaviour
    {
        [Header("Passthrough Settings")]
        [Tooltip("Start with passthrough on")]
        [SerializeField] private bool passthroughOnStart = true;

        [Tooltip("Background color when passthrough is off")]
        [SerializeField] private Color fallbackBackground = new Color(0.05f, 0.05f, 0.08f, 1f);

        private Camera _camera;
        private ARCameraManager _cameraManager;

        /// <summary>True while the platform's passthrough subsystem is actually running.</summary>
        public bool IsPassthroughActive =>
            _cameraManager != null && _cameraManager.enabled &&
            _cameraManager.subsystem != null && _cameraManager.subsystem.running;

        private void Start()
        {
            SetPassthroughEnabled(passthroughOnStart);

            if (passthroughOnStart && !IsPassthroughActive)
            {
                Debug.LogWarning("[Passthrough] AR camera subsystem is not running. On a headset, enable " +
                    "'Android XR: AR Session' and 'Android XR: AR Camera' under " +
                    "Project Settings > XR Plug-in Management > OpenXR (Android tab).");
            }
        }

        /// <summary>Toggle passthrough on/off (switch between MR and VR mode).</summary>
        public void SetPassthroughEnabled(bool enabled)
        {
            if (_camera == null)
                _camera = GetComponent<Camera>();
            if (_cameraManager == null && !TryGetComponent(out _cameraManager))
                _cameraManager = gameObject.AddComponent<ARCameraManager>();

            // Passthrough shows wherever the rendered image is transparent
            _camera.clearFlags = CameraClearFlags.SolidColor;
            _camera.backgroundColor = enabled ? Color.clear : fallbackBackground;
            _cameraManager.enabled = enabled;

            Debug.Log($"[Passthrough] Requested {(enabled ? "on" : "off")}, running={IsPassthroughActive}");
        }
    }
}

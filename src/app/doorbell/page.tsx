"use client";

import React, { useState, useEffect, useRef } from "react";
import {
  Camera,
  CameraOff,
  Mic,
  Volume2,
  RotateCw,
  Power,
  Users,
  Settings,
  Database,
  Play,
  Square,
  UserPlus,
  X,
  Trash2,
} from "lucide-react";
import ProtectedRoute from "@/components/auth/ProtectedRoute";
import GlassBar from '@/components/glass/GlassBar';
import DeviceSubnav from '@/components/glass/DeviceSubnav';
import { useAuth } from "@/context/AuthContext";
import {
  getAllDevices,
  getDeviceHistory,
  getLatestVisitors,
  deleteFaceDetection,
  deleteDeviceLog,
  sendCommand,
  getFaceDatabaseInfo,
  syncFaceDatabase,
  renameFace,
  setFaceName,
  deleteLastFace
} from "@/services/devices.service";
import { getCookie } from "@/utils/cookies";
import type { FaceDatabaseInfo, Visitor } from "@/services/devices.service";
import type { Device } from "@/types/dashboard";
import { notify, confirmDialog } from '@/components/glass/GlassRuntime';
import { ModalPortal } from '@/components/glass/ModalPortal';
import { useModalTransition } from '@/components/glass/useModalTransition';
import StationPresetPicker, { DEFAULT_STATION_URL } from '@/components/glass/StationPresetPicker';
import GlassSelect from "@/components/glass/GlassSelect";
import { PageSkeleton } from '@/components/glass/Skeleton';
import { DoorbellAvStream } from "@/services/doorbell-stream.service";

interface ActivityEvent {
  id: string;
  type:
  | "heartbeat"
  | "face_detection"
  | "command"
  | "device_state"
  | "device_log";
  timestamp: any; // Firestore timestamp or ISO string
  data: any;
}

/* Nine tiles is three full rows of the 112px avatar grid. */
const VISITOR_PREVIEW = 9;

/**
 * Plain-language names for the firmware's command verbs.
 *
 * The activity feed printed the wire format — "Command: amp_play",
 * "Command: camera_restart" — which is the board talking to itself. Ground
 * rule 9. Unknown verbs still fall through to the raw action rather than
 * being swallowed, so a new firmware command shows up rather than vanishing.
 */
const COMMAND_COPY: Record<string, string> = {
  amp_play: 'Started playing audio',
  amp_stop: 'Stopped the audio',
  amp_volume: 'Changed the volume',
  camera_restart: 'Restarted the camera',
  camera_start: 'Started the camera',
  camera_stop: 'Stopped the camera',
  mic_start: 'Opened the microphone',
  mic_stop: 'Closed the microphone',
  add_face: 'Started enrolling a face',
  rename_face: 'Renamed a face',
  delete_last_face: 'Removed the last face',
  sync_database: 'Synced the face database',
  restart: 'Restarted the doorbell',
};

function commandCopy(action?: string): string {
  if (!action) return 'Ran a command';
  return COMMAND_COPY[action] ?? `Ran ${action.replace(/_/g, ' ')}`;
}

export default function DoorbellControlPage() {
  const { user } = useAuth();
  // Deleting visitors and logs is admin-only (the backend enforces it too)
  const isAdmin = user?.role === "admin";
  const [doorbellDevice, setDoorbellDevice] = useState<Device | null>(null);
  const [loading, setLoading] = useState(true);
  const [commandLoading, setCommandLoading] = useState<string | null>(null);

  // Control states
  const [cameraActive, setCameraActive] = useState(false);
  const [micActive, setMicActive] = useState(false);
  const [faceRecognition, setFaceRecognition] = useState(false);
  // aac-320 is not a preset value, so the picker read "Choose station" on load.
  // Same fix as the hub and the broadcast card — one shared default.
  const [ampUrl, setAmpUrl] = useState<string>(DEFAULT_STATION_URL);
  const [ampVolume, setAmpVolume] = useState(10);
  const [wifiSsid, setWifiSsid] = useState("");
  const [wifiPassword, setWifiPassword] = useState("");
  const [showWifiSettings, setShowWifiSettings] = useState(false);

  // Activity history
  const [recentActivity, setRecentActivity] = useState<ActivityEvent[]>([]);

  // Face database info
  const [faceDatabaseInfo, setFaceDatabaseInfo] =
    useState<FaceDatabaseInfo | null>(null);

  // Latest visitors
  const [latestVisitors, setLatestVisitors] = useState<Visitor[]>([]);

  // Visitor details modal
  const [selectedVisitor, setSelectedVisitor] = useState<Visitor | null>(null);
  const [showVisitorDetails, setShowVisitorDetails] = useState(false);

  // Settings modal
  const [showSettings, setShowSettings] = useState(false);
  const [customDeviceId, setCustomDeviceId] = useState("");
  const [savedDeviceId, setSavedDeviceId] = useState<string | null>(null);

  // Add face modal
  const [showAddFaceModal, setShowAddFaceModal] = useState(false);
  const [newFaceName, setNewFaceName] = useState("");

  // Recognize and name modal
  const [showRecognizeAndNameModal, setShowRecognizeAndNameModal] = useState(false);
  const [recognizeNameInput, setRecognizeNameInput] = useState("");

  // Rename face modal
  const [showRenameFaceModal, setShowRenameFaceModal] = useState(false);
  // Kept as text so the field can be empty while typing; parsed on submit.
  const [renameFaceId, setRenameFaceId] = useState<string>("");
  const [renameNewName, setRenameNewName] = useState("");

  // Delete last face confirmation
  const [showDeleteLastConfirm, setShowDeleteLastConfirm] = useState(false);
  /* The rail showed every detection at once — a contact sheet nobody
     reads, and tall enough to set the height of the whole page. Nine is
     three rows: enough to answer "has anyone been by?" at a glance. */
  const [showAllVisitors, setShowAllVisitors] = useState(false);

  /* Each modal is held on screen for its exit animation. selectedVisitor
     is latched too, because closing clears it and the card would empty
     out halfway through fading. */
  const wifiModal = useModalTransition(showWifiSettings);
  const addFaceModal = useModalTransition(showAddFaceModal);
  const renameFaceModal = useModalTransition(showRenameFaceModal);
  const deleteLastModal = useModalTransition(showDeleteLastConfirm);
  const settingsModal = useModalTransition(showSettings);
  const visitorModal = useModalTransition(showVisitorDetails ? selectedVisitor : null);
  const shownVisitor = visitorModal.value;

  // Stream display states
  const [streamError, setStreamError] = useState<string | null>(null);
  const [audioMuted, setAudioMuted] = useState(false);
  const [streamConnecting, setStreamConnecting] = useState(false);
  const [audioContext, setAudioContext] = useState<AudioContext | null>(null);
  const [audioDebugInfo, setAudioDebugInfo] = useState<string>("Initializing...");
  const [videoFrameUrl, setVideoFrameUrl] = useState<string | null>(null);
  // Frames per second actually arriving in this browser; null until measured.
  const [videoFps, setVideoFps] = useState<number | null>(null);
  const avStreamRef = useRef<DoorbellAvStream | null>(null);

  /* A stopped camera used to look like a frozen one. The WebSocket stays open
     when the doorbell stops its camera — frames simply stop — so the last
     picture stayed up under a green LIVE badge. Two signals now catch it:
     the frames themselves (at 5 FPS, a few seconds of silence is not
     buffering), and the doorbell's own camera_active report. */
  const lastFrameAtRef = useRef<number | null>(null);
  const [frameAgeMs, setFrameAgeMs] = useState<number | null>(null);
  /* When the doorbell reported its camera off while this page showed it on. */
  const [cameraStoppedAt, setCameraStoppedAt] = useState<number | null>(null);
  /* Last Start/Stop press. A camera_active report older than this predates
     the press and must not undo it (the doorbell takes a few seconds to
     confirm a camera_start). */
  const lastToggleAtRef = useRef(0);
  const cameraActiveRef = useRef(cameraActive);
  useEffect(() => { cameraActiveRef.current = cameraActive; }, [cameraActive]);

  // Load saved device_id from localStorage on mount
  useEffect(() => {
    const saved = localStorage.getItem("doorbell_device_id");
    if (saved) {
      setSavedDeviceId(saved);
      setCustomDeviceId(saved);
    }
  }, []);

  const streamDeviceId = savedDeviceId || doorbellDevice?.device_id || null;

  // One WebSocket carries timestamped JPEG and compressed audio packets.
  useEffect(() => {
    if ((!cameraActive && !micActive) || !streamDeviceId) {
      avStreamRef.current?.disconnect();
      avStreamRef.current = null;
      setVideoFrameUrl(null);
      setVideoFps(null);
      return;
    }

    let currentFrameUrl: string | null = null;
    lastFrameAtRef.current = null;
    setFrameAgeMs(null);
    const stream = new DoorbellAvStream({
      apiUrl: process.env.NEXT_PUBLIC_API_URL || "http://localhost:5000",
      deviceId: streamDeviceId,
      onVideoFrame: (jpeg) => {
        if (currentFrameUrl) URL.revokeObjectURL(currentFrameUrl);
        currentFrameUrl = URL.createObjectURL(jpeg);
        lastFrameAtRef.current = Date.now();
        setFrameAgeMs(0);
        setVideoFrameUrl(currentFrameUrl);
        setStreamError(null);
      },
      onVideoFps: setVideoFps,
      onStatus: setAudioDebugInfo,
      onError: setStreamError,
    });

    avStreamRef.current = stream;
    stream.setAudioContext(audioContext);
    stream.setMuted(audioMuted);
    stream.connect();

    return () => {
      stream.disconnect();
      if (avStreamRef.current === stream) avStreamRef.current = null;
      if (currentFrameUrl) URL.revokeObjectURL(currentFrameUrl);
      setVideoFrameUrl(null);
      setVideoFps(null);
    };
  }, [cameraActive, micActive, streamDeviceId]);

  /* How long since the last frame, re-read every second while the camera is on. */
  useEffect(() => {
    if (!cameraActive) {
      setFrameAgeMs(null);
      return;
    }
    const tick = setInterval(() => {
      const last = lastFrameAtRef.current;
      setFrameAgeMs(last == null ? null : Date.now() - last);
    }, 1000);
    return () => clearInterval(tick);
  }, [cameraActive]);

  useEffect(() => {
    avStreamRef.current?.setAudioContext(audioContext);
  }, [audioContext]);

  useEffect(() => {
    avStreamRef.current?.setMuted(audioMuted);
  }, [audioMuted]);

  // Get the effective device_id (custom or from backend)
  const getEffectiveDeviceId = () => {
    return savedDeviceId || doorbellDevice?.device_id || null;
  };

  useEffect(() => {
    const fetchDeviceStatus = async () => {
      try {
        const devicesStatus = await getAllDevices();
        const doorbell = devicesStatus.devices.find(
          (d) => d.type === "doorbell"
        );

        if (doorbell) {
          setDoorbellDevice(doorbell);

          // Use custom device_id if set, otherwise use the one from backend
          const deviceIdToUse = savedDeviceId || doorbell.device_id;

          // Fetch recent activity
          if (deviceIdToUse) {
            const history = await getDeviceHistory(deviceIdToUse, 10);
            if (history.history) {
              setRecentActivity(history.history);
            }

            // Fetch face database info
            const faceDbInfo = await getFaceDatabaseInfo(deviceIdToUse);
            setFaceDatabaseInfo(faceDbInfo);

            // Fetch latest visitors
            const visitorsData = await getLatestVisitors(deviceIdToUse, 20);
            if (visitorsData.status === 'ok') {
              setLatestVisitors(Array.isArray(visitorsData.visitors) ? visitorsData.visitors : []);
            }

            // Fetch actual camera/mic status from backend
            try {
              const authToken = getCookie("auth_token");
              const statusResponse = await fetch(
                `${process.env.NEXT_PUBLIC_API_URL || "http://localhost:5000"
                }/api/v1/devices/${deviceIdToUse}/status`,
                {
                  headers: {
                    Authorization: `Bearer ${authToken || ""}`,
                  },
                }
              );

              if (statusResponse.ok) {
                const statusData = await statusResponse.json();
                console.log("Doorbell status fetched:", statusData); // Debug log
                /* The endpoint returns camera_active at the top level, not
                   under `data`. Reading statusData.data meant this branch
                   never ran, so the page never heard that the doorbell had
                   turned its camera off and kept showing the last frame. */
                const state = statusData.data ?? statusData;
                const reportedAt =
                  typeof state?.last_updated?._seconds === "number"
                    ? state.last_updated._seconds * 1000
                    : null;
                if (statusData.status === "ok" && reportedAt != null && reportedAt > lastToggleAtRef.current) {
                  const cameraOn = !!state.camera_active;
                  if (cameraActiveRef.current && !cameraOn) setCameraStoppedAt(reportedAt);
                  if (cameraOn) setCameraStoppedAt(null);
                  setCameraActive(cameraOn);
                  setMicActive(!!state.mic_active);
                }
              }
            } catch (statusError) {
              console.error(
                "Error fetching doorbell camera/mic status:",
                statusError
              );
            }
          }
        }
      } catch (error) {
        console.error("Error fetching doorbell status:", error);
      } finally {
        setLoading(false);
      }
    };

    fetchDeviceStatus();
    // Refresh every 5 seconds
    const interval = setInterval(fetchDeviceStatus, 5000);
    return () => clearInterval(interval);
  }, [savedDeviceId]);

  const getStatusClass = () => {
    if (!doorbellDevice || !doorbellDevice.last_seen) return "status-offline";

    const lastSeenDate = new Date(doorbellDevice.last_seen);
    const now = new Date();
    const diffMinutes = (now.getTime() - lastSeenDate.getTime()) / 60000;

    if (diffMinutes < 2) return "status-online";
    if (diffMinutes < 5) return "status-warning";
    return "status-offline";
  };

  const getStatusText = () => {
    if (!doorbellDevice || !doorbellDevice.last_seen) return "OFFLINE";

    const lastSeenDate = new Date(doorbellDevice.last_seen);
    const now = new Date();
    const diffMinutes = Math.floor(
      (now.getTime() - lastSeenDate.getTime()) / 60000
    );

    if (diffMinutes < 2) return "ONLINE";
    if (diffMinutes < 5) return `LAST SEEN ${diffMinutes}M AGO`;
    return "OFFLINE";
  };

  const isDeviceOffline = () => {
    return getStatusClass() === "status-offline";
  };

  // Settings handlers
  const handleSaveSettings = () => {
    if (customDeviceId.trim()) {
      localStorage.setItem("doorbell_device_id", customDeviceId.trim());
      setSavedDeviceId(customDeviceId.trim());
      setShowSettings(false);
      void notify("Device ID saved successfully!");
    } else {
      void notify("Please enter a valid device ID");
    }
  };

  const handleClearSettings = () => {
    localStorage.removeItem("doorbell_device_id");
    setSavedDeviceId(null);
    setCustomDeviceId("");
    setShowSettings(false);
    void notify("Device ID cleared. Using backend default.");
  };

  // Helper function to check if stream is ready
  const waitForStreamReady = async (deviceId: string, maxAttempts = 15, delayMs = 1000): Promise<boolean> => {
    const apiUrl = process.env.NEXT_PUBLIC_API_URL || "http://localhost:5000";
    const authToken = getCookie("auth_token");

    for (let attempt = 1; attempt <= maxAttempts; attempt++) {
      try {
        console.log(`[Stream Check] Attempt ${attempt}/${maxAttempts} - Checking if stream is ready...`);

        // Check the actual camera stream endpoint (not just snapshot)
        // Use AbortController to timeout the request after 3 seconds
        const controller = new AbortController();
        const timeoutId = setTimeout(() => controller.abort(), 3000);

        try {
          const response = await fetch(`${apiUrl}/api/v1/stream/camera/${deviceId}`, {
            headers: {
              Authorization: `Bearer ${authToken || ""}`,
            },
            signal: controller.signal,
          });

          clearTimeout(timeoutId);

          if (response.ok) {
            console.log(`[Stream Check] ✓ Stream is ready! (attempt ${attempt})`);
            // Abort the stream fetch since we just wanted to check availability
            controller.abort();
            return true;
          }

          console.log(`[Stream Check] Stream not ready yet (status: ${response.status}), waiting...`);
        } catch (fetchError: any) {
          clearTimeout(timeoutId);
          // AbortError is expected when we cancel the request
          if (fetchError.name !== 'AbortError') {
            console.log(`[Stream Check] Error fetching stream (attempt ${attempt}):`, fetchError.message);
          }
        }
      } catch (error) {
        console.log(`[Stream Check] Error checking stream (attempt ${attempt}):`, error);
      }

      // Wait before next attempt (unless it's the last one)
      if (attempt < maxAttempts) {
        await new Promise(resolve => setTimeout(resolve, delayMs));
      }
    }

    console.log(`[Stream Check] ✗ Stream did not become ready after ${maxAttempts} attempts`);
    return false;
  };

  // Camera control handlers
  const handleCameraToggle = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    setCommandLoading("camera");
    setStreamError(null);
    lastToggleAtRef.current = Date.now();
    setCameraStoppedAt(null);

    try {
      if (cameraActive) {
        // Stopping camera - also deactivate mic and clean up audio
        await sendCommand(deviceId, 'mic_stop');
        await sendCommand(deviceId, 'camera_stop');
        setCameraActive(false);
        setMicActive(false);

        // Clean up audio context
        if (audioContext) {
          audioContext.close();
          setAudioContext(null);
        }
        setAudioDebugInfo("Audio stopped");
      } else {
        // Create/resume Web Audio while this user gesture is still active.
        // Browsers commonly reject audio startup after the later network awaits.
        let streamAudioContext = audioContext;
        if (!streamAudioContext) {
          streamAudioContext = new (window.AudioContext || (window as any).webkitAudioContext)({
            sampleRate: 16000,
          });
          setAudioContext(streamAudioContext);
        }
        void streamAudioContext.resume();

        // Camera and microphone are independent device commands. Send both in
        // order so the firmware starts its audio capture/ADPCM task as well as
        // the JPEG producer.
        console.log("[Camera] Sending camera_start and mic_start commands...");
        await sendCommand(deviceId, 'camera_start');
        await sendCommand(deviceId, 'mic_start');

        // Show connecting state
        setStreamConnecting(true);
        console.log("[Camera] Waiting for stream to become ready...");

        // Wait for stream to actually start (max 15 seconds)
        const isReady = await waitForStreamReady(deviceId, 15, 1000);

        setStreamConnecting(false);

        if (isReady) {
          console.log("[Camera] ✓ Stream endpoint is ready, activating camera display");
          setCameraActive(true);

          // Both device commands were queued successfully; enable local playback.
          setMicActive(true);
          console.log("[Mic] ✓ mic_start queued, audio will start streaming");
          setAudioDebugInfo("Starting audio stream...");

        } else {
          console.error("[Camera] ✗ Stream did not start in time");
          setStreamError("Camera started but stream is not available yet. Please wait a moment and try again.");
          // Don't set cameraActive to true since stream isn't ready
        }
      }
    } catch (error) {
      console.error("Error toggling camera:", error);
      setStreamConnecting(false);
      setStreamError("Failed to toggle camera. Please try again.");
    } finally {
      setCommandLoading(null);
    }
  };

  const handleCameraRestart = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    setCommandLoading("camera_restart");
    try {
      await sendCommand(deviceId, 'camera_restart');
      void notify("Camera restart command sent");
    } catch (error) {
      console.error("Error restarting camera:", error);
      void notify("Failed to restart camera");
    } finally {
      setCommandLoading(null);
    }
  };

  // Microphone mute/unmute handler (frontend only, no backend command)
  const handleMicToggle = () => {
    if (!micActive) {
      // Mic is not started via camera, can't just mute/unmute
      console.log("[Mic] Cannot toggle - mic only works when camera stream is active");
      return;
    }

    const nextMuted = !audioMuted;
    setAudioMuted(nextMuted);

    if (!nextMuted && audioContext?.state === "suspended") {
      void audioContext.resume();
    }

    if (nextMuted) {
      console.log("[Mic] ✓ Audio muted (frontend only)");
      setAudioDebugInfo("Audio muted");
    } else {
      console.log("[Mic] ✓ Audio unmuted (frontend only)");
      setAudioDebugInfo("Starting audio stream...");
    }
  };

  // Amplifier control handlers
  const handlePlayAmplifier = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId || !ampUrl) return;

    setCommandLoading("amp_play");
    try {
      const response = await sendCommand(deviceId, 'amp_play', { url: ampUrl });
      if (response.status === "ok") {
        void notify("Amplifier play command sent");
      } else {
        console.error("Failed to play amplifier:", response);
        void notify("Failed to play amplifier");
      }
    } catch (error) {
      console.error("Error playing amplifier:", error);
      void notify("Failed to play amplifier");
    } finally {
      setCommandLoading(null);
    }
  };

  const handleStopAmplifier = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    setCommandLoading("amp_stop");
    try {
      const response = await sendCommand(deviceId, 'amp_stop');
      if (response.status === "ok") {
        void notify("Amplifier stopped");
      } else {
        console.error("Failed to stop amplifier:", response);
        void notify("Failed to stop amplifier");
      }
    } catch (error) {
      console.error("Error stopping amplifier:", error);
      void notify("Failed to stop amplifier");
    } finally {
      setCommandLoading(null);
    }
  };

  const handleRestartAmplifier = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    setCommandLoading("amp_restart");
    try {
      const response = await sendCommand(deviceId, 'amp_restart');
      if (response.status === "ok") {
        void notify("Amplifier restart command sent");
      } else {
        console.error("Failed to restart amplifier:", response);
        void notify("Failed to restart amplifier");
      }
    } catch (error) {
      console.error("Error restarting amplifier:", error);
      void notify("Failed to restart amplifier");
    } finally {
      setCommandLoading(null);
    }
  };

  const handleVolumeChange = (newVolume: number) => {
    // Update local state immediately for responsive UI
    setAmpVolume(newVolume);
  };

  const handleVolumeSend = async (finalVolume: number) => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    // Send volume command to backend only when user releases slider
    try {
      const response = await sendCommand(deviceId, 'amp_volume', { level: finalVolume });

      // Check backend response
      if (response.status === "ok") {
        console.log(`Volume set to ${finalVolume}: ${response.message}`);
      } else {
        console.error("Failed to set volume:", response);
        void notify("Failed to set amplifier volume");
      }
    } catch (error) {
      console.error("Error setting amplifier volume:", error);
      void notify("Failed to set amplifier volume");
    }
  };

  const handleSetAmplifierWifi = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    if (!wifiSsid || !wifiPassword) {
      void notify("Please enter both SSID and password");
      return;
    }

    setCommandLoading("amp_wifi");
    try {
      const response = await sendCommand(deviceId, 'amp_wifi', { ssid: wifiSsid, password: wifiPassword });
      if (response.status === "ok") {
        void notify(
          "WiFi credentials saved. Amplifier will use new credentials on next stream."
        );
        setWifiSsid("");
        setWifiPassword("");
        setShowWifiSettings(false);
      } else {
        console.error("Failed to set WiFi:", response);
        void notify("Failed to set amplifier WiFi");
      }
    } catch (error) {
      console.error("Error setting amplifier WiFi:", error);
      void notify("Failed to set amplifier WiFi");
    } finally {
      setCommandLoading(null);
    }
  };

  // Face recognition handlers
  const handleFaceRecognitionToggle = () => {
    setFaceRecognition(!faceRecognition);
  };

  const handleSyncDatabase = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    setCommandLoading("sync_database");
    try {
      // Call single sync endpoint - backend/ESP32 handles all three operations
      await syncFaceDatabase(deviceId);
      console.log("✓ Face database sync command queued");

      void notify(
        "Database sync command queued!\n\nThe device will execute:\n• Face count\n• Database check\n• Face list\n\nCheck device serial output for results."
      );
    } catch (error) {
      console.error("Error syncing database:", error);
      void notify("Failed to sync database.");
    } finally {
      setCommandLoading(null);
    }
  };

  const handleAddFace = () => {
    setShowAddFaceModal(true);
  };

  const handleSubmitAddFace = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    if (!newFaceName || !newFaceName.trim()) {
      void notify("Please enter a name for the face.");
      return;
    }

    setCommandLoading("add_face");
    try {
      const authToken = getCookie("auth_token");
      const response = await fetch(
        `${process.env.NEXT_PUBLIC_API_URL || "http://localhost:5000"}/api/v1/devices/${deviceId}/face/enroll`,
        {
          method: "POST",
          headers: {
            Authorization: `Bearer ${authToken || ""}`,
            "Content-Type": "application/json",
          },
          body: JSON.stringify({
            user_name: newFaceName.trim(),
          }),
        }
      );

      const data = await response.json();

      if (response.ok && data.status === "ok") {
        console.log(`✓ Face enrollment command queued:`, data);
        void notify(
          `Face enrollment started for "${newFaceName}"!\n\nCommand ID: ${data.command_id}\n\nPlease position your face in front of the camera.\n\n${data.message}`
        );

        // Reset form and close modal
        setNewFaceName("");
        setShowAddFaceModal(false);

        // Refresh face database info after adding
        const faceDbInfo = await getFaceDatabaseInfo(deviceId);
        setFaceDatabaseInfo(faceDbInfo);
      } else {
        console.error("Failed to enroll face:", data);
        void notify(`Failed to start face enrollment: ${data.message || "Unknown error"}`);
      }
    } catch (error) {
      console.error("Error adding face:", error);
      void notify("Failed to start face enrollment. Please try again.");
    } finally {
      setCommandLoading(null);
    }
  };

  // Rename face handler
  const handleRenameFaceSubmit = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    if (!renameNewName || !renameNewName.trim()) {
      void notify("Please enter a new name.");
      return;
    }

    const faceId = Number.parseInt(renameFaceId, 10);
    if (!Number.isInteger(faceId) || faceId < 1) {
      void notify("Choose who to rename.");
      return;
    }
    const currentName = faceDatabaseInfo?.faces?.find((face) => face.id === faceId)?.name;

    setCommandLoading("rename_face");
    try {
      const response = await renameFace(deviceId, faceId, renameNewName.trim());

      if (response.status === "ok") {
        console.log(`✓ Rename face command queued:`, response);
        void notify(
          `${currentName ? `"${currentName}"` : `Face ID ${faceId}`} will be renamed to "${renameNewName.trim()}".`
        );

        // Reset form and close modal
        setRenameNewName("");
        setRenameFaceId("");
        setShowRenameFaceModal(false);

        // Refresh face database info
        const faceDbInfo = await getFaceDatabaseInfo(deviceId);
        setFaceDatabaseInfo(faceDbInfo);
      } else {
        console.error("Failed to rename face:", response);
        void notify(`Failed: ${response.message || "Unknown error"}`);
      }
    } catch (error) {
      console.error("Error renaming face:", error);
      void notify("Failed to rename face. Please try again.");
    } finally {
      setCommandLoading(null);
    }
  };

  // Delete last face handler
  const handleDeleteLastFace = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    setCommandLoading("delete_last_face");
    setShowDeleteLastConfirm(false);
    try {
      const response = await deleteLastFace(deviceId);

      if (response.status === "ok") {
        console.log(`✓ Delete last face command queued:`, response);
        void notify(
          `Last enrolled face will be deleted.\n\n${response.message || ""}`
        );

        // Refresh face database info
        const faceDbInfo = await getFaceDatabaseInfo(deviceId);
        setFaceDatabaseInfo(faceDbInfo);
      } else {
        console.error("Failed to delete last face:", response);
        void notify(`Failed: ${response.message || "Unknown error"}`);
      }
    } catch (error) {
      console.error("Error deleting last face:", error);
      void notify("Failed to delete face. Please try again.");
    } finally {
      setCommandLoading(null);
    }
  };

  // System control handler
  const handleSystemRestart = async () => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    if (
      !await confirmDialog(
        "It will be offline for about 30 seconds. Nobody will be recognised while it reboots.",
        { title: "Restart the doorbell?", danger: true, okLabel: "Restart" }
      )
    ) {
      return;
    }

    setCommandLoading("system_restart");
    try {
      await sendCommand(deviceId, 'system_restart');
      void notify("System restart command sent. Device will reboot shortly.");
    } catch (error) {
      console.error("Error restarting system:", error);
      void notify("Failed to restart system");
    } finally {
      setCommandLoading(null);
    }
  };

  // Visitor details handler
  const handleVisitorClick = (visitor: Visitor) => {
    setSelectedVisitor(visitor);
    setShowVisitorDetails(true);
  };

  /* Deleting is for cleaning out entries that should never have been
     recorded (a firmware bug logged a visitor on every face delete, for
     example). Face detections and device logs can be deleted; status,
     heartbeat and command rows cannot. */
  const isDeletableEvent = (event: ActivityEvent) =>
    event.type === "face_detection" || event.type === "device_log";

  // Drops deleted entries from both lists so the page updates straight away
  const forgetDeleted = (faceIds: Set<string>, logIds: Set<string>) => {
    setLatestVisitors((prev) => prev.filter((v) => !faceIds.has(v.id)));
    setRecentActivity((prev) =>
      prev.filter((e) =>
        !(e.type === "face_detection" && faceIds.has(e.id)) &&
        !(e.type === "device_log" && logIds.has(e.id))
      )
    );
  };

  const handleDeleteVisitor = async (visitor: Visitor) => {
    const deviceId = getEffectiveDeviceId();
    if (!deviceId) return;

    if (
      !await confirmDialog(
        "The visit and its photo will be removed for good.",
        { title: `Delete this visit by ${visitor.name}?`, danger: true, okLabel: "Delete" }
      )
    ) {
      return;
    }

    try {
      await deleteFaceDetection(deviceId, visitor.id);
      forgetDeleted(new Set([visitor.id]), new Set());
      setShowVisitorDetails(false);
    } catch (error) {
      console.error("Error deleting visitor:", error);
      void notify("Could not delete this visit. Please try again.");
    }
  };

  // One activity row can stand for several identical events ("· 3 times");
  // deleting the row deletes all of them.
  const handleDeleteActivity = async (events: ActivityEvent[]) => {
    const deviceId = getEffectiveDeviceId();
    const targets = events.filter(isDeletableEvent);
    if (!deviceId || targets.length === 0) return;

    const what = targets[0].type === "face_detection" ? "visit" : "log entry";
    const count = targets.length > 1 ? `${targets.length} ${what === "visit" ? "visits" : "log entries"}` : `this ${what}`;
    if (
      !await confirmDialog(
        targets[0].type === "face_detection"
          ? "Visits are removed with their photos, for good."
          : "Log entries are removed for good.",
        { title: `Delete ${count}?`, danger: true, okLabel: "Delete" }
      )
    ) {
      return;
    }

    const results = await Promise.allSettled(
      targets.map((e) =>
        e.type === "face_detection"
          ? deleteFaceDetection(deviceId, e.id)
          : deleteDeviceLog(deviceId, e.id)
      )
    );

    const faceIds = new Set<string>();
    const logIds = new Set<string>();
    let failed = 0;
    results.forEach((r, i) => {
      if (r.status === "rejected") {
        failed += 1;
        console.error("Error deleting activity entry:", r.reason);
        return;
      }
      (targets[i].type === "face_detection" ? faceIds : logIds).add(targets[i].id);
    });
    forgetDeleted(faceIds, logIds);

    if (failed > 0) {
      void notify(`Could not delete ${failed} of ${targets.length}. Please try again.`);
    }
  };

  const formatActivityTime = (timestamp: any) => {
    // Handle Firestore timestamp or ISO string
    let date: Date;
    if (timestamp?.toDate) {
      date = timestamp.toDate();
    } else if (typeof timestamp === "string") {
      date = new Date(timestamp);
    } else if (timestamp?._seconds) {
      // Handle Firestore timestamp object with _seconds
      date = new Date(timestamp._seconds * 1000);
    } else if (typeof timestamp === "number") {
      // Handle Unix timestamp (milliseconds)
      date = new Date(timestamp);
    } else {
      // If no valid timestamp, return 'N/A' instead of current time
      return "N/A";
    }
    return date.toLocaleTimeString("en-US", {
      hour: "2-digit",
      minute: "2-digit",
    });
  };

  const getActivityDescription = (event: ActivityEvent) => {
    if (event.type === "face_detection") {
      const recognized = event.data?.recognized || false;
      const name = event.data?.name || "Unknown";
      const confidence = event.data?.confidence * 100 || 0;
      if (recognized && name !== "Unknown") {
        // "CFD" is the firmware's abbreviation, not a word.
        return `${name} was recognised · ${confidence.toFixed(0)}% match`;
      }
      return "Someone the camera did not recognise";
    }
    if (event.type === "command") {
      // "Command: amp_play" is the wire format. Name what happened.
      return commandCopy(event.data?.action);
    }
    if (event.type === "heartbeat") {
      const uptime = event.data?.uptime_ms
        ? Math.floor(event.data.uptime_ms / 60000)
        : 0;
      return `Heartbeat (uptime: ${uptime}m)`;
    }
    if (event.type === "device_state") {
      const ip = event.data?.ip_address || "N/A";
      const heap = event.data?.free_heap
        ? Math.floor(event.data.free_heap / 1024)
        : 0;
      return `Device state (IP: ${ip}, Heap: ${heap}KB)`;
    }
    if (event.type === "device_log") {
      const message = event.data?.message || "Log entry";
      const errorMsg = event.data?.error_message;
      if (errorMsg) {
        return `${message}: ${errorMsg}`;
      }
      return message;
    }
    return "Activity detected";
  };

  /* Runs of the same event collapse into one row with a count. The board
     re-sends a command until it is acked, so an offline doorbell filled
     the whole feed with four identical "Started playing audio" lines and
     pushed the face detections out of view. */
  const collapsedActivity = React.useMemo(() => {
    const rows: { event: ActivityEvent; events: ActivityEvent[]; description: string; repeats: number }[] = [];
    for (const event of recentActivity) {
      const description = getActivityDescription(event);
      const last = rows[rows.length - 1];
      if (last && last.description === description) {
        last.repeats += 1;
        last.events.push(event);
        continue;
      }
      rows.push({ event, events: [event], description, repeats: 1 });
      if (rows.length === 6) break;
    }
    return rows;
    // getActivityDescription is a stable local helper.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [recentActivity]);

  const getActivityStatus = (event: ActivityEvent) => {
    if (event.type === "face_detection") {
      return event.data?.recognized ? "Known" : "Unknown";
    }
    if (event.type === "command") {
      const status = event.data?.status || "pending";
      if (status === "stale") return "Stale";
      return status.charAt(0).toUpperCase() + status.slice(1);
    }
    if (event.type === "heartbeat") {
      return "Active";
    }
    if (event.type === "device_state") {
      return "Online";
    }
    if (event.type === "device_log") {
      const level = event.data?.level || "INFO";
      return level.charAt(0).toUpperCase() + level.slice(1).toLowerCase();
    }
    return "Event";
  };

  const getActivityStatusClass = (event: ActivityEvent) => {
    if (event.type === "face_detection") {
      return event.data?.recognized ? "status-safe" : "status-warning";
    }
    if (event.type === "command") {
      const status = event.data?.status || "pending";
      if (status === "completed") return "status-safe";
      if (status === "failed") return "status-danger";
      if (status === "stale") return "status-warning";
      return "status-warning";
    }
    if (event.type === "heartbeat" || event.type === "device_state") {
      return "status-safe";
    }
    if (event.type === "device_log") {
      const level = event.data?.level?.toUpperCase() || "INFO";
      if (level === "ERROR" || level === "CRITICAL") return "status-danger";
      if (level === "WARNING" || level === "WARN") return "status-warning";
      return "status-safe";
    }
    return "status-safe";
  };

  const statusClass = getStatusClass();
  const statusTone = statusClass === "status-online" ? "" : statusClass === "status-warning" ? " is-warn" : " is-off";
  const effectiveDeviceId = getEffectiveDeviceId();

  /* At 5 FPS, 4 s without a frame is a stall, not jitter: dim the picture and
     say so. After 10 s drop the frozen frame altogether. */
  const FRAME_STALE_MS = 4000;
  const FRAME_STOPPED_MS = 10000;
  const frameStale = cameraActive && !!videoFrameUrl && frameAgeMs != null && frameAgeMs >= FRAME_STALE_MS;
  const frameStopped = cameraActive && !!videoFrameUrl && frameAgeMs != null && frameAgeMs >= FRAME_STOPPED_MS;
  const clockTime = (ms: number) =>
    new Date(ms).toLocaleTimeString("en-GB", { hour: "2-digit", minute: "2-digit", second: "2-digit" });
  const knownVisitors = latestVisitors.filter((visitor) => visitor.recognized).length;
  const visitorCount = latestVisitors.length;
  const dbHealthOk = faceDatabaseInfo?.db_status === "valid";
  const dbStatusLabel = faceDatabaseInfo?.db_status || "unknown";
  const closeAddFaceModal = () => {
    if (commandLoading !== "add_face") {
      setShowAddFaceModal(false);
      setNewFaceName("");
    }
  };
  const closeRenameFaceModal = () => {
    if (commandLoading !== "rename_face") {
      setShowRenameFaceModal(false);
      setRenameNewName("");
      setRenameFaceId("");
    }
  };
  const formatVisitorTime = (visitor: Visitor) => {
    const stamp = visitor.detected_at || visitor.timestamp;
    if (!stamp) return "N/A";
    const value = stamp._seconds ? stamp._seconds * 1000 : stamp;
    return new Date(value).toLocaleTimeString("en-US", { hour: "2-digit", minute: "2-digit" });
  };

  if (loading) {
    return (
      <ProtectedRoute>
        <PageSkeleton label="Checking the doorbell connection." variant="device" />
      </ProtectedRoute>
    );
  }

  return (
    <ProtectedRoute>
      <div className="g-page">
        {/* Red/blue colour correction: see DoorbellColorFilter, rendered from the root layout. */}

        <GlassBar />

        <div className="device-page-heading">
          <div className="g-title">
            <h1>Front door</h1>
            <p>
              {isDeviceOffline()
                ? "The doorbell is not reporting, so the camera and microphone cannot be reached."
                : "Watch the door, talk to whoever is there, and manage the faces it knows."}
            </p>
          </div>
          <div className="device-page-heading__controls">
            <DeviceSubnav current="doorbell" />
            <span className={`g-pill${statusTone}`}><i /> {getStatusText()}</span>
          </div>
        </div>

        <div className="doorbell-layout">
          <div className="doorbell-main">
            <section className="g-pane g-card doorbell-live">
              <header>
                <h2>Live view</h2>
                <div className="g-row g-row--wrap" style={{ gap: "var(--s-2)" }}>
                  <button className="g-btn g-btn--ghost" type="button" onClick={handleCameraToggle} disabled={commandLoading === "camera" || isDeviceOffline()}>
                    <Camera size={16} aria-hidden="true" />
                    {commandLoading === "camera" ? "Working" : cameraActive ? "Stop stream" : "Start stream"}
                  </button>
                  <button className="g-btn g-btn--ghost" type="button" onClick={handleMicToggle} disabled={!micActive || isDeviceOffline()}>
                    <Mic size={16} aria-hidden="true" />
                    {!micActive ? "Mic auto" : audioMuted ? "Unmute" : "Mute"}
                  </button>
                </div>
              </header>

              <div className="g-media" style={{ minHeight: 320 }}>
                {(cameraActive || streamConnecting) && (
                  <span className="g-media__badge" title="Video frames received by this browser per second">
                    {/* Amber when frames have stopped (NO SIGNAL), or the stream is open but frames have nearly stopped. */}
                    <span className={`g-dot ${frameStale || (!streamConnecting && videoFps !== null && videoFps < 1) ? "g-dot--warn" : "g-dot--ok"}`} />{" "}
                    {streamConnecting ? "CONNECTING" : frameStale ? "NO SIGNAL" : "LIVE"}
                    {!streamConnecting && !frameStale && videoFps !== null && <span className="g-mono">· {videoFps.toFixed(1)} FPS</span>}
                  </span>
                )}
                {streamConnecting ? (
                  <div className="g-media__empty">
                    <Camera size={40} aria-hidden="true" />
                    <p style={{ margin: 0 }}>Connecting to camera stream<br /><span className="g-dim">Waiting for the ESP32 stream.</span></p>
                  </div>
                ) : effectiveDeviceId && cameraActive && videoFrameUrl && !frameStopped ? (
                  <>
                    <img
                      className={`doorbell-color-corrected${frameStale ? " doorbell-frame--stale" : ""}`}
                      src={videoFrameUrl}
                      alt={frameStale ? "Last camera picture (not live)" : "Live camera feed"}
                      style={{ width: "100%", height: "100%", minHeight: 320, objectFit: "contain", display: "block" }}
                    />
                    {frameStale && (
                      <div className="g-media__overlay" role="status">
                        <p>
                          Waiting for the camera…
                          <br />
                          <span>Last picture {Math.round((frameAgeMs ?? 0) / 1000)} s ago</span>
                        </p>
                      </div>
                    )}
                  </>
                ) : frameStopped ? (
                  <div className="g-media__empty" role="status">
                    <CameraOff size={40} aria-hidden="true" />
                    <p style={{ margin: 0 }}>
                      <span className="g-media__title">The camera stopped sending pictures</span>
                      <br />
                      <span className="g-dim">
                        Last picture at {lastFrameAtRef.current ? clockTime(lastFrameAtRef.current) : "an unknown time"}. It will
                        show here again if the camera restarts. If not, stop and start the stream, or check the doorbell.
                      </span>
                    </p>
                  </div>
                ) : !cameraActive && cameraStoppedAt ? (
                  <div className="g-media__empty" role="status">
                    <CameraOff size={40} aria-hidden="true" />
                    <p style={{ margin: 0 }}>
                      <span className="g-media__title">The doorbell turned its camera off</span>
                      <br />
                      <span className="g-dim">At {clockTime(cameraStoppedAt)}. Start the stream to watch again.</span>
                    </p>
                  </div>
                ) : (
                  <div className="g-media__empty">
                    <Camera size={40} aria-hidden="true" />
                    <p style={{ margin: 0 }}>{!effectiveDeviceId ? "No device paired" : cameraActive ? "Waiting for the first frame" : "Camera is not active"}<br /><span className="g-dim">{cameraActive ? "The combined stream is connected and warming up." : "Start the camera to view the live stream."}</span></p>
                  </div>
                )}
              </div>

              {streamError && <div className="g-error" style={{ marginTop: "var(--s-4)" }}>{streamError}</div>}
              {effectiveDeviceId && (cameraActive || micActive) && (
                <p className="g-sub" style={{ textAlign: "center" }}>Streaming from <span className="g-mono">{effectiveDeviceId}</span></p>
              )}

              {effectiveDeviceId && micActive && (
                <div className="g-tile" style={{ marginTop: "var(--s-4)", display: "flex", alignItems: "center", gap: "var(--s-3)" }}>
                  <Mic size={20} aria-hidden="true" style={{ color: "var(--accent)", flex: "none" }} />
                  <div style={{ flex: 1, minWidth: 0 }}>
                    <div style={{ fontSize: "14px", fontWeight: 600 }}>Audio stream {audioMuted ? "muted" : "playing"}</div>
                    <div className="g-sub" style={{ margin: "2px 0 0", fontSize: "12px" }}>IMA ADPCM · 16 kHz · mono</div>
                  </div>
                  <span className={`g-chip ${audioMuted ? "g-chip--warn" : "g-chip--ok"}`}>{audioMuted ? "Muted" : "Connected"}</span>
                </div>
              )}

              {effectiveDeviceId && micActive && !audioMuted && (
                <div className="g-log" style={{ marginTop: "var(--s-4)" }}>
                  <div><strong>Combined audio/video WebSocket</strong></div>
                  <div>Status: {audioDebugInfo}</div>
                  <div>Transport: one timestamped binary stream</div>
                  <div>Format: JPEG{cameraActive && videoFps !== null ? ` ${videoFps.toFixed(1)} FPS measured` : ""} + IMA ADPCM 16 kHz mono</div>
                </div>
              )}
            </section>

            <section className="g-pane g-card doorbell-people">
              <header><h2>Recognised people</h2><span className={`g-chip ${dbHealthOk ? "g-chip--ok" : "g-chip--warn"}`}>{dbHealthOk ? "Database healthy" : dbStatusLabel}</span></header>
              <div className="g-tile" style={{ marginBottom: "var(--s-4)" }}>
                <p className="g-label">People enrolled</p>
                <div className="g-metric-sm g-num" style={{ marginTop: 6 }}>{faceDatabaseInfo?.count ?? 0}</div>
              </div>
              <p className="g-label" style={{ marginBottom: 8 }}>Enrolled</p>
              {faceDatabaseInfo?.faces?.length ? (
                <div className="g-row g-row--wrap" style={{ gap: 6, marginBottom: "var(--s-5)" }}>
                  {faceDatabaseInfo.faces.map((face) => <span key={face.id} className="g-chip">{face.id} · {face.name}</span>)}
                </div>
              ) : (
                <p className="g-sub" style={{ marginBottom: "var(--s-5)" }}>No enrolled faces reported by the device.</p>
              )}
              <div className="g-row g-row--wrap" style={{ gap: "var(--s-2)" }}>
                <button className="g-btn g-btn--ghost" type="button" onClick={handleFaceRecognitionToggle}>{faceRecognition ? "Set idle" : "Trigger recognition"}</button>
                <button className="g-btn g-btn--ghost" type="button" onClick={handleSyncDatabase} disabled={commandLoading === "sync_database"}><Database size={16} aria-hidden="true" />{commandLoading === "sync_database" ? "Syncing" : "Sync now"}</button>
                {user?.role === "admin" && <button className="g-btn g-btn--primary" type="button" onClick={handleAddFace} disabled={commandLoading === "add_face"}><UserPlus size={16} aria-hidden="true" />Add a person</button>}
                {user?.role === "admin" && <button className="g-btn g-btn--ghost" type="button" onClick={() => { setRenameFaceId(faceDatabaseInfo?.faces?.[0] ? String(faceDatabaseInfo.faces[0].id) : ""); setShowRenameFaceModal(true); }} disabled={commandLoading === "rename_face"}>Rename</button>}
                {user?.role === "admin" && <button className="g-btn g-btn--danger" type="button" onClick={() => setShowDeleteLastConfirm(true)} disabled={commandLoading === "delete_last_face"}>Remove last</button>}
              </div>
              <p className="g-sub" style={{ fontSize: "12px" }}>Adding and removing people is admin-only.</p>
            </section>

            <section className="g-pane g-card doorbell-audio">
              <header>
                <div>
                  <h2>Chime and audio</h2>
                  <p className="g-sub">Play a station through the doorbell speaker.</p>
                </div>
                <span className="g-label">Doorbell speaker</span>
              </header>
              <div className="doorbell-audio__body">
                <div className="g-field g-field--mono">
                  <label htmlFor="db-url">Audio source</label>
                  <div className="doorbell-audio__source">
                    <input id="db-url" type="url" value={ampUrl} onChange={(e) => setAmpUrl(e.target.value)} placeholder="Paste a stream URL" />
                    <StationPresetPicker value={ampUrl} onChange={setAmpUrl} ariaLabel="Choose a doorbell station preset" />
                  </div>
                </div>

                <div className="doorbell-audio__volume">
                  <div className="doorbell-audio__volume-head">
                    <label htmlFor="db-vol">Playback volume</label>
                    <output htmlFor="db-vol">{ampVolume}<small>/21</small></output>
                  </div>
                  <input
                    id="db-vol"
                    className="g-slider"
                    type="range"
                    min="0"
                    max="21"
                    value={ampVolume}
                    onChange={(e) => handleVolumeChange(parseInt(e.target.value))}
                    onMouseUp={(e) => handleVolumeSend(parseInt((e.target as HTMLInputElement).value))}
                    onTouchEnd={(e) => handleVolumeSend(parseInt((e.target as HTMLInputElement).value))}
                    style={{ backgroundImage: `linear-gradient(to right, var(--accent) 0 ${(ampVolume / 21) * 100}%, var(--sunken) ${(ampVolume / 21) * 100}% 100%)` }}
                  />
                  <div className="doorbell-audio__scale" aria-hidden="true"><span>Quiet</span><span>Full</span></div>
                </div>

                <div className="doorbell-audio__actions">
                  <button className="g-btn g-btn--primary" type="button" onClick={handlePlayAmplifier} disabled={commandLoading === "amp_play"}>
                    <Play size={16} aria-hidden="true" />
                    {commandLoading === "amp_play" ? "Starting" : "Play stream"}
                  </button>
                  <button className="g-btn g-btn--ghost" type="button" onClick={handleStopAmplifier} disabled={commandLoading === "amp_stop"}>
                    <Square size={15} aria-hidden="true" />
                    {commandLoading === "amp_stop" ? "Stopping" : "Stop"}
                  </button>
                  <button className="g-btn g-btn--ghost doorbell-audio__restart" type="button" onClick={handleRestartAmplifier} disabled={commandLoading === "amp_restart"}>
                    <RotateCw size={15} aria-hidden="true" />
                    {commandLoading === "amp_restart" ? "Restarting" : "Restart amplifier"}
                  </button>
                </div>
              </div>
            </section>

            <section className="g-pane g-card">
              <header><h2>Submodule command</h2><span className="g-label">Maintenance</span></header>
              <div className="g-grid g-grid--2">
                <button className="g-action g-action--icon" type="button" onClick={handleCameraRestart} disabled={commandLoading === "camera_restart"}>
                  <Camera size={18} aria-hidden="true" />
                  <span className="g-action__copy">
                    <strong>{commandLoading === "camera_restart" ? "Restarting camera" : "Restart camera"}</strong>
                    <small>Use this when the live stream stops responding.</small>
                  </span>
                </button>
                <button className="g-action g-action--icon" type="button" onClick={handleRestartAmplifier} disabled={commandLoading === "amp_restart"}>
                  <Volume2 size={18} aria-hidden="true" />
                  <span className="g-action__copy">
                    <strong>{commandLoading === "amp_restart" ? "Restarting amplifier" : "Restart amplifier"}</strong>
                    <small>Restarts only the audio board.</small>
                  </span>
                </button>
                <button className="g-action g-action--icon" type="button" onClick={() => setShowWifiSettings(true)} disabled={commandLoading === "amp_wifi"}>
                  <Settings size={18} aria-hidden="true" />
                  <span className="g-action__copy">
                    <strong>Amplifier Wi-Fi</strong>
                    <small>Send SSID and password to the amplifier.</small>
                  </span>
                </button>
                <button className="g-action g-action--icon" type="button" onClick={handleSystemRestart} disabled={commandLoading === "system_restart"}>
                  <Power size={18} aria-hidden="true" />
                  <span className="g-action__copy">
                    <strong>{commandLoading === "system_restart" ? "Restarting system" : "Restart doorbell"}</strong>
                    <small>The device will be offline for about 30 seconds.</small>
                  </span>
                </button>
              </div>
            </section>
          </div>

          <div className="doorbell-rail">
            <section className="g-pane g-card doorbell-visitors">
              <header>
                <h2>Who&apos;s been by</h2>
                {latestVisitors.length > VISITOR_PREVIEW ? (
                  <button className="g-btn g-btn--ghost" type="button" onClick={() => setShowAllVisitors(v => !v)}>
                    {showAllVisitors ? 'Show fewer' : `All ${latestVisitors.length}`}
                  </button>
                ) : (
                  <span className="g-label">{latestVisitors.length} recent</span>
                )}
              </header>
              {latestVisitors.length > 0 ? (
                <div className="g-avatars">
                  {(showAllVisitors ? latestVisitors : latestVisitors.slice(0, VISITOR_PREVIEW)).map((visitor) => (
                    <button
                      key={visitor.id}
                      type="button"
                      className={`g-avatar ${visitor.recognized ? "g-avatar--known" : "g-avatar--unknown"}`}
                      onClick={() => handleVisitorClick(visitor)}
                      style={{ border: 0, background: "transparent", color: "inherit", padding: 0, cursor: "pointer" }}
                    >
                      <span className="g-avatar__img">
                        {visitor.image ? (
                          <img className="doorbell-color-corrected" src={visitor.image} alt={visitor.name} style={{ width: "100%", height: "100%", objectFit: "cover" }} onError={(e) => { (e.target as HTMLImageElement).style.display = "none"; }} />
                        ) : (
                          <Users size={30} aria-hidden="true" />
                        )}
                      </span>
                      <b>{visitor.name}</b>
                      <span>{formatVisitorTime(visitor)}</span>
                    </button>
                  ))}
                </div>
              ) : (
                <div className="g-empty"><Users size={32} aria-hidden="true" /><strong>No visitors yet</strong><p>The latest face detections will appear here.</p></div>
              )}
              <p className="g-sub">{knownVisitors} recognised. Unknown visitors stay amber until named.</p>
            </section>

            <section className="g-pane g-card doorbell-activity">
              <header><h2>Recent activity</h2><span className="g-label">last 10</span></header>
              {recentActivity.length > 0 ? (
                <div className="g-list">
                  {collapsedActivity.map(({ event, events, description, repeats }, index) => (
                    <div key={event.id || index} className="g-list__row">
                      <i className={`g-dot ${getActivityStatusClass(event) === "status-danger" ? "g-dot--crit" : getActivityStatusClass(event) === "status-warning" ? "g-dot--warn" : "g-dot--ok"}`} />
                      <p>
                        {description}
                        <span>
                          {formatActivityTime(event.timestamp)}
                          {repeats > 1 && ` · ${repeats} times`}
                        </span>
                      </p>
                      <span className="doorbell-activity__end">
                        <span className={`g-chip ${getActivityStatusClass(event) === "status-danger" ? "g-chip--crit" : getActivityStatusClass(event) === "status-warning" ? "g-chip--warn" : "g-chip--ok"}`}>{getActivityStatus(event)}</span>
                        {isAdmin && isDeletableEvent(event) && (
                          <button
                            className="g-icon-btn"
                            type="button"
                            onClick={() => void handleDeleteActivity(events)}
                            aria-label={repeats > 1 ? `Delete these ${repeats} entries` : "Delete this entry"}
                            title="Delete"
                          >
                            <Trash2 size={13} strokeWidth={2} aria-hidden="true" />
                          </button>
                        )}
                      </span>
                    </div>
                  ))}
                </div>
              ) : (
                <div className="g-empty"><Database size={32} aria-hidden="true" /><strong>No recent activity</strong><p>Doorbell events will appear here after the first heartbeat.</p></div>
              )}
            </section>

              <section className="g-pane g-card">
                <header><h2>Device information</h2><button className="g-btn g-btn--ghost" type="button" onClick={() => setShowSettings(true)}>Pair device</button></header>
                <dl className="g-info">
                  <div><dt>Device ID</dt><dd>{doorbellDevice?.device_id || "N/A"}</dd></div>
                  <div><dt>Status</dt><dd>{getStatusText()}</dd></div>
                  <div><dt>IP address</dt><dd>{isDeviceOffline() ? "-" : doorbellDevice?.ip_address || "N/A"}</dd></div>
                  <div><dt>Last seen</dt><dd>{doorbellDevice?.last_seen ? new Date(doorbellDevice.last_seen).toLocaleString() : "Never"}</dd></div>
                  <div><dt>Wi-Fi signal</dt><dd>{isDeviceOffline() ? "-" : doorbellDevice?.wifi_rssi ? `${doorbellDevice.wifi_rssi} dBm` : "N/A"}</dd></div>
                  <div><dt>Free heap</dt><dd>{isDeviceOffline() ? "-" : doorbellDevice?.free_heap ? `${(doorbellDevice.free_heap / 1024).toFixed(1)} KB` : "N/A"}</dd></div>
                  <div><dt>Uptime</dt><dd>{isDeviceOffline() ? "-" : doorbellDevice?.uptime_ms ? `${Math.floor(doorbellDevice.uptime_ms / 3600000)}h ${Math.floor((doorbellDevice.uptime_ms % 3600000) / 60000)}m` : "N/A"}</dd></div>
                </dl>
              </section>
          </div>
        </div>
      </div>

      {wifiModal.render && (
        <ModalPortal>
          <div className={wifiModal.className} role="dialog" aria-modal="true" aria-labelledby="m-wifi-h" onClick={() => setShowWifiSettings(false)}>
            <div className="g-pane g-modal__card" onClick={(e) => e.stopPropagation()}>
              <div className="g-modal__head"><div><h2 id="m-wifi-h">Amplifier Wi-Fi settings</h2><p>Send network credentials to the audio board.</p></div><button className="g-icon-btn" type="button" onClick={() => setShowWifiSettings(false)} aria-label="Close"><X size={15} strokeWidth={2} aria-hidden="true" /></button></div>
              <div className="g-stack">
                <div className="g-field"><label htmlFor="wifi-ssid">Wi-Fi SSID</label><input id="wifi-ssid" type="text" value={wifiSsid} onChange={(e) => setWifiSsid(e.target.value)} /></div>
                <div className="g-field"><label htmlFor="wifi-password">Wi-Fi password</label><input id="wifi-password" type="password" value={wifiPassword} onChange={(e) => setWifiPassword(e.target.value)} /></div>
              </div>
              <div className="g-modal__foot"><button className="g-btn g-btn--ghost" type="button" onClick={() => setShowWifiSettings(false)}>Cancel</button><button className="g-btn g-btn--primary" type="button" onClick={handleSetAmplifierWifi} disabled={commandLoading === "amp_wifi"}>{commandLoading === "amp_wifi" ? "Saving" : "Save"}</button></div>
            </div>
          </div>
        </ModalPortal>
      )}

      {addFaceModal.render && (
        <ModalPortal>
          <div className={addFaceModal.className} role="dialog" aria-modal="true" aria-labelledby="m-addface-h" onClick={closeAddFaceModal}>
            <div className="g-pane g-modal__card" onClick={(e) => e.stopPropagation()}>
              <div className="g-modal__head"><div><h2 id="m-addface-h">Add a person</h2><p>They need to stand in front of the camera while the doorbell captures their face.</p></div><button className="g-icon-btn" type="button" onClick={closeAddFaceModal} aria-label="Close"><X size={15} strokeWidth={2} aria-hidden="true" /></button></div>
              <div className="g-field"><label htmlFor="face-name">Their name</label><input id="face-name" type="text" value={newFaceName} onChange={(e) => setNewFaceName(e.target.value)} placeholder="Mum" disabled={commandLoading === "add_face"} /><span className="g-field__hint">Shown in the activity log whenever they are recognised.</span></div>
              <div className="g-modal__foot"><button className="g-btn g-btn--ghost" type="button" onClick={closeAddFaceModal} disabled={commandLoading === "add_face"}>Cancel</button><button className="g-btn g-btn--primary" type="button" onClick={handleSubmitAddFace} disabled={commandLoading === "add_face"}>{commandLoading === "add_face" ? "Processing" : "Start capture"}</button></div>
            </div>
          </div>
        </ModalPortal>
      )}

      {renameFaceModal.render && (
        <ModalPortal>
          <div className={renameFaceModal.className} role="dialog" aria-modal="true" aria-labelledby="m-rename-h" onClick={closeRenameFaceModal}>
            <div className="g-pane g-modal__card" onClick={(e) => e.stopPropagation()}>
              <div className="g-modal__head"><div><h2 id="m-rename-h">Rename a person</h2><p>Changes the name on their stored face, not the face itself.</p></div><button className="g-icon-btn" type="button" onClick={closeRenameFaceModal} aria-label="Close"><X size={15} strokeWidth={2} aria-hidden="true" /></button></div>
              <div className="g-stack">
                {faceDatabaseInfo?.faces?.length ? (
                  /* Pick the person, not a number to remember. */
                  <div className="g-field">
                    <label htmlFor="rename-face-id">Person</label>
                    <GlassSelect
                      id="rename-face-id"
                      value={renameFaceId}
                      onChange={setRenameFaceId}
                      disabled={commandLoading === "rename_face"}
                      placeholder="Choose who to rename"
                      options={faceDatabaseInfo.faces.map((face) => ({
                        value: String(face.id),
                        label: face.name || `Face ${face.id}`,
                        hint: `Face ID ${face.id}`,
                      }))}
                    />
                  </div>
                ) : (
                  /* Face list not loaded: a plain id field that can be cleared
                     (it used to snap back to 1, so nothing else could be typed). */
                  <div className="g-field">
                    <label htmlFor="rename-face-id">Face ID</label>
                    <input
                      id="rename-face-id"
                      type="text"
                      inputMode="numeric"
                      pattern="[0-9]*"
                      placeholder="e.g. 2"
                      value={renameFaceId}
                      onChange={(e) => setRenameFaceId(e.target.value.replace(/\D/g, ""))}
                      disabled={commandLoading === "rename_face"}
                    />
                  </div>
                )}
                <div className="g-field"><label htmlFor="rename-face-name">New name</label><input id="rename-face-name" type="text" value={renameNewName} onChange={(e) => setRenameNewName(e.target.value)} placeholder="Natthapat" disabled={commandLoading === "rename_face"} /></div>
              </div>
              <div className="g-modal__foot"><button className="g-btn g-btn--ghost" type="button" onClick={closeRenameFaceModal} disabled={commandLoading === "rename_face"}>Cancel</button><button className="g-btn g-btn--primary" type="button" onClick={handleRenameFaceSubmit} disabled={commandLoading === "rename_face"}>{commandLoading === "rename_face" ? "Renaming" : "Rename"}</button></div>
            </div>
          </div>
        </ModalPortal>
      )}

      {deleteLastModal.render && (
        <ModalPortal>
          <div className={deleteLastModal.className} role="dialog" aria-modal="true" aria-labelledby="m-delete-h" onClick={() => setShowDeleteLastConfirm(false)}>
            <div className="g-pane g-modal__card" onClick={(e) => e.stopPropagation()}>
              <div className="g-modal__head"><div><h2 id="m-delete-h">Remove the last enrolled face?</h2><p>The doorbell will stop recognising that person. You can add them again later.</p></div></div>
              <div className="g-modal__foot"><button className="g-btn g-btn--ghost" type="button" onClick={() => setShowDeleteLastConfirm(false)}>Cancel</button><button className="g-btn g-btn--danger" type="button" onClick={handleDeleteLastFace} disabled={commandLoading === "delete_last_face"}>{commandLoading === "delete_last_face" ? "Removing" : "Remove"}</button></div>
            </div>
          </div>
        </ModalPortal>
      )}

      {settingsModal.render && (
        <ModalPortal>
          <div className={settingsModal.className} role="dialog" aria-modal="true" aria-labelledby="m-settings-h" onClick={() => setShowSettings(false)}>
            <div className="g-pane g-modal__card" onClick={(e) => e.stopPropagation()}>
              <div className="g-modal__head"><div><h2 id="m-settings-h">Doorbell settings</h2><p>Only change this if the app should point at a different board.</p></div><button className="g-icon-btn" type="button" onClick={() => setShowSettings(false)} aria-label="Close"><X size={15} strokeWidth={2} aria-hidden="true" /></button></div>
              <div className="g-field g-field--mono"><label htmlFor="dev-id">Device ID</label><input id="dev-id" type="text" value={customDeviceId} onChange={(e) => setCustomDeviceId(e.target.value)} placeholder="db_001" /><span className="g-field__hint">Leave blank to use whatever the server reports.</span></div>
              <div className="g-modal__foot"><button className="g-btn g-btn--ghost" type="button" onClick={handleClearSettings}>Use server default</button><button className="g-btn g-btn--primary" type="button" onClick={handleSaveSettings}>Save</button></div>
            </div>
          </div>
        </ModalPortal>
      )}

      {visitorModal.render && shownVisitor && (
        <ModalPortal>
          <div className={visitorModal.className} role="dialog" aria-modal="true" aria-labelledby="m-visitor-h" onClick={() => setShowVisitorDetails(false)}>
            <div className="g-pane g-modal__card g-modal__card--wide" onClick={(e) => e.stopPropagation()}>
              <div className="g-modal__head"><div><h2 id="m-visitor-h">{shownVisitor.name}</h2><p>{shownVisitor.recognized ? "Recognised visitor" : "Unknown visitor"}</p></div><button className="g-icon-btn" type="button" onClick={() => setShowVisitorDetails(false)} aria-label="Close"><X size={15} strokeWidth={2} aria-hidden="true" /></button></div>
              <div className="g-grid g-grid--2">
                <div className={`g-avatar ${shownVisitor.recognized ? "g-avatar--known" : "g-avatar--unknown"}`}>
                  <div className="g-avatar__img" style={{ maxWidth: 240, width: "100%", justifySelf: "center" }}>
                    {shownVisitor.image ? <img className="doorbell-color-corrected" src={shownVisitor.image} alt={shownVisitor.name} style={{ width: "100%", height: "100%", objectFit: "cover" }} /> : <Users size={48} aria-hidden="true" />}
                  </div>
                </div>
                <div className="g-stack">
                  <dl className="g-info">
                    <div><dt>Status</dt><dd>{shownVisitor.recognized ? "Recognised" : "Unknown"}</dd></div>
                    <div><dt>Confidence</dt><dd>{shownVisitor.confidence > 0 ? `${(shownVisitor.confidence * 100).toFixed(1)}%` : "N/A"}</dd></div>
                    <div><dt>Detected at</dt><dd>{shownVisitor.detected_at ? new Date(shownVisitor.detected_at._seconds ? shownVisitor.detected_at._seconds * 1000 : shownVisitor.detected_at).toLocaleString("en-US", { dateStyle: "medium", timeStyle: "short" }) : "N/A"}</dd></div>
                    <div><dt>Detection ID</dt><dd>{shownVisitor.id}</dd></div>
                  </dl>
                  {shownVisitor.confidence > 0 && <div><div className="g-meter-row"><span className="g-label">Confidence</span><b>{(shownVisitor.confidence * 100).toFixed(0)}%</b></div><div className="g-meter"><i className={shownVisitor.recognized ? "" : "is-warn"} style={{ width: `${shownVisitor.confidence * 100}%` }} /></div></div>}
                </div>
              </div>
              {isAdmin && (
                <div className="g-modal__foot">
                  <button className="g-btn g-btn--danger" type="button" onClick={() => void handleDeleteVisitor(shownVisitor)}>
                    <Trash2 size={15} aria-hidden="true" />Delete this visit
                  </button>
                </div>
              )}
            </div>
          </div>
        </ModalPortal>
      )}
    </ProtectedRoute>
  );
}

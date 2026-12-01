'use client';

import React, { useEffect, useState } from 'react';
import { useRouter } from 'next/navigation';
import { Cpu, Droplet, Radio, Thermometer, Wind, Zap } from 'lucide-react';
import type { DevicesStatus, Device } from '@/types/dashboard';
import { relativeTime } from '@/utils/time';
import { batteryLabel, batteryText } from '@/utils/battery';
import { ModalPortal } from '@/components/glass/ModalPortal';
import { useModalTransition } from '@/components/glass/useModalTransition';
import {
  getDeviceStatusClass as getStatusClass,
  getDeviceStatusText as getStatusText,
} from '@/services/devices.service';

interface SystemStatusCardProps {
  devicesStatus: DevicesStatus | null;
  isExpanded?: boolean;
  /* Controlled view for the Devices page, which puts the toggle in its own
     section header (HardwareViewToggle). Leave unset and the panel shows
     its own toggle, as in the home page's dialog. */
  viewMode?: HardwareView;
}

export type HardwareView = 'devices' | 'sensors';
type ViewMode = HardwareView;

export function HardwareViewToggle({ value, onChange }: { value: HardwareView; onChange: (v: HardwareView) => void }) {
  return (
    <div className="g-seg" data-choice aria-label="Show devices or sensors">
      <button type="button" aria-current={value === 'devices' ? 'true' : undefined} onClick={() => onChange('devices')}>
        <Cpu size={15} aria-hidden="true" /> Devices
      </button>
      <button type="button" aria-current={value === 'sensors' ? 'true' : undefined} onClick={() => onChange('sensors')}>
        <Radio size={15} aria-hidden="true" /> Sensors
      </button>
    </div>
  );
}

const SENSOR_TYPES = new Set(['sensor', 'gas_sensor']);
const RING_CIRCUMFERENCE = 56.5;

function isSensor(device: Device) {
  return SENSOR_TYPES.has(device.type);
}

function deviceKind(device: Device) {
  return device.type?.replace(/_/g, ' ') || 'device';
}

function formatTimestamp(timestamp: any): string {
  if (!timestamp) return 'Never';

  try {
    const date = timestamp.seconds
      ? new Date(timestamp.seconds * 1000)
      : timestamp.toDate && typeof timestamp.toDate === 'function'
        ? timestamp.toDate()
        : new Date(timestamp);

    if (Number.isNaN(date.getTime())) return 'Never';
    return relativeTime(date);
  } catch {
    return 'Never';
  }
}

function formatUptime(ms?: number) {
  if (!ms) return 'N/A';
  const hours = Math.floor(ms / 3600000);
  const minutes = Math.floor((ms % 3600000) / 60000);
  return `${hours}h ${minutes}m`;
}

function statusChipClass(online: boolean, lastSeen?: string | null, type?: string) {
  const status = getStatusClass(online, lastSeen || null, type);
  if (status.includes('online') || online) return 'g-chip g-chip--ok';
  if (status.includes('warning')) return 'g-chip g-chip--warn';
  return 'g-chip';
}

function dotClass(device: Device) {
  if (!device.online) return 'g-dot g-dot--off';
  const battery = getBatteryPercent(device);
  if (battery !== undefined && battery <= 20) return 'g-dot g-dot--warn';
  return 'g-dot g-dot--ok';
}

/** Doorbell, hub and door lock run from the wall; they have no battery to report. */
function isMainsPowered(device: Device) {
  return device.type === 'doorbell' || device.type === 'hub' || device.type === 'main_lcd'
    || device.type === 'actuator' || device.device_id?.startsWith('dl_');
}

function getBatteryPercent(device: Device): number | undefined {
  if (isSensor(device) && device.sensor_data) return device.sensor_data.battery_percent;
  return device.battery;
}

function batteryRingClass(battery: number | undefined, online: boolean) {
  if (!online || battery === undefined) return 'g-ring__fill is-idle';
  if (battery <= 10) return 'g-ring__fill is-crit';
  if (battery <= 25) return 'g-ring__fill is-warn';
  return 'g-ring__fill';
}

function BatteryRing({ battery, online, label }: { battery?: number; online: boolean; label: string }) {
  const pct = online && battery !== undefined ? Math.max(0, Math.min(100, battery)) : 0;
  const dash = ((pct / 100) * RING_CIRCUMFERENCE).toFixed(1);

  return (
    <svg className="g-ring" viewBox="0 0 24 24" role="img" aria-label={label}>
      <circle className="g-ring__track" cx="12" cy="12" r="9" />
      <circle
        className={batteryRingClass(battery, online)}
        cx="12"
        cy="12"
        r="9"
        strokeDasharray={`${dash} ${RING_CIRCUMFERENCE}`}
        transform="rotate(-90 12 12)"
      />
    </svg>
  );
}

function DeviceName({ device }: { device: Device }) {
  return (
    <div className="g-row">
      <i className={dotClass(device)} />
      <div>
        <strong style={{ display: 'block', fontWeight: 600 }}>{device.name || deviceKind(device)}</strong>
        <span className="g-dim g-mono" style={{ fontSize: '12px' }}>{device.device_id || 'N/A'}</span>
      </div>
    </div>
  );
}

export function SystemStatusCard({ devicesStatus, isExpanded = false, viewMode: controlledView }: SystemStatusCardProps) {
  const router = useRouter();
  const [viewMode, setViewMode] = useState<ViewMode>('devices');
  const [selectedSensor, setSelectedSensor] = useState<Device | null>(null);
  // Latched so the card keeps its readings through the closing animation.
  const sensorModal = useModalTransition(selectedSensor);
  const shownSensor = sensorModal.value;

  const allDevices = devicesStatus?.devices || [];
  const doorbellDevice = allDevices.find((device) => device.type === 'doorbell');
  const hubDevice = allDevices.find((device) => device.type === 'hub' || device.type === 'main_lcd');

  const sensorDevices = allDevices.filter(isSensor);
  // The expanded panel's Devices tab: every board that is not a room sensor,
  // door locks included, so its count and its table describe the same list.
  const boardDevices = allDevices.filter((device) => !isSensor(device));
  const onlineBoards = boardDevices.filter((device) => device.online).length;
  const onlineSensors = sensorDevices.filter((device) => device.online).length;

  /** The freshest last_seen we hold across every board. */
  const lastHeardFrom = allDevices.length
    ? relativeTime(
        allDevices
          .map((device) => (device.last_seen ? new Date(device.last_seen).getTime() : 0))
          .reduce((a, b) => Math.max(a, b), 0) || null,
      )
    : 'never';

  useEffect(() => {
    if (!selectedSensor) return;
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape') setSelectedSensor(null);
    };
    document.addEventListener('keydown', onKeyDown);
    return () => document.removeEventListener('keydown', onKeyDown);
  }, [selectedSensor]);

  const handleDeviceClick = (device: Device) => (event: React.MouseEvent) => {
    event.stopPropagation();
    if (device.type === 'doorbell') router.push('/doorbell');
    if (device.type === 'hub' || device.type === 'main_lcd') router.push('/hub');
  };

  const compactDevices = [doorbellDevice, hubDevice].filter(Boolean) as Device[];

  if (!isExpanded) {
    return (
      <>
        <header>
          <h2>Devices</h2>
          {/* The authoritative count from the backend's summary. The
              nonSensor/sensor subsets below exclude door locks, so they
              sum to 5 of 6 and disagree with the stat strip. */}
          <span className="g-label">{devicesStatus?.summary.online ?? 0} of {devicesStatus?.summary.total ?? 0} online</span>
        </header>

        {compactDevices.length > 0 ? (
          <div className="g-list">
            {compactDevices.map((device) => {
              const battery = getBatteryPercent(device);
              return (
                <div className="g-list__row" key={device.device_id}>
                  <i className={dotClass(device)} />
                  <p>
                    {device.name || deviceKind(device)}
                    <span>{getStatusText(device.online, device.last_seen || null, device.type)} · {formatTimestamp(device.last_seen)}</span>
                  </p>
                  <button className="g-icon-btn" onClick={handleDeviceClick(device)} aria-label={`Open ${device.name || deviceKind(device)}`}>
                    {device.type === 'doorbell' ? <Radio size={15} /> : <Cpu size={15} />}
                  </button>
                  {battery !== undefined && (
                    <div className="g-row" style={{ gridColumn: '2 / 4', marginTop: 'var(--s-1)' }}>
                      <BatteryRing battery={battery} online={device.online} label={batteryLabel(device.name || deviceKind(device), battery, device.online)} />
                      <span className="g-mono g-dim">{batteryText(battery, device.online)}</span>
                    </div>
                  )}
                </div>
              );
            })}
          </div>
        ) : (
          <div className="g-empty">
            <strong>No devices reporting</strong>
            <p>Doorbell and hub status will appear when the backend returns devices.</p>
          </div>
        )}

        {/* "System health · 6 attention" restated the card's own header
             ("0 of 6 online") in a second vocabulary, and a bare 6 labelled
             "attention" reads as a score. Say the one thing the header does
             not: how the room sensors are doing specifically. */}
        <div className="g-tile" style={{ marginTop: 'var(--s-4)' }}>
          <div className="g-row g-row--between">
            <div>
              <p className="g-label">Room sensors</p>
              <p className="g-sub">
                {sensorDevices.length === 0
                  ? 'None paired yet'
                  : onlineSensors === 0
                    ? 'None are reporting right now'
                    : onlineSensors === sensorDevices.length
                      ? 'All reporting'
                      : `${sensorDevices.length - onlineSensors} not reporting`}
              </p>
            </div>
            <div className={`g-metric-sm g-num ${onlineSensors < sensorDevices.length ? 'is-warn' : ''}`}>
              {onlineSensors}
              <small>of {sensorDevices.length}</small>
            </div>
          </div>
        </div>
      </>
    );
  }

  const view: ViewMode = controlledView ?? viewMode;
  const displayDevices = view === 'devices' ? boardDevices : sensorDevices;

  return (
    <div className="g-stack">
      {/* The "No need attention" pill is gone: the tiles below already say
          how many are online, and the table marks each one that is not. */}
      {!controlledView && <HardwareViewToggle value={viewMode} onChange={setViewMode} />}

      <div className="dash-modal-grid">
        <div className="g-tile">
          <p className="g-label">Devices online</p>
          <div className="g-metric-sm g-num">{onlineBoards}<small>of {boardDevices.length}</small></div>
        </div>
        <div className="g-tile">
          <p className="g-label">Sensors online</p>
          <div className="g-metric-sm g-num">{onlineSensors}<small>of {sensorDevices.length}</small></div>
        </div>
        {/* This read `new Date()` — the clock, not a sync. It showed the
            current time whether or not anything had reported, so it said
            "Last sync 19:47" while every board had been silent since March.
            The real answer is the freshest last_seen we hold. */}
        <div className="g-tile">
          <p className="g-label">Last heard from</p>
          <div className="g-metric-word">{lastHeardFrom}</div>
        </div>
      </div>

      {displayDevices.length > 0 ? (
        <div className="g-scroll">
          <table className="g-table" aria-label={view === 'devices' ? 'System devices' : 'System sensors'}>
            <thead>
              <tr>
                <th>{view === 'devices' ? 'Device' : 'Sensor'}</th>
                <th>Type</th>
                <th>Status</th>
                <th>Battery</th>
                <th>Last seen</th>
                <th className="g-num-cell">Action</th>
              </tr>
            </thead>
            <tbody>
              {displayDevices.map((device) => {
                const battery = getBatteryPercent(device);
                const canOpen = device.type === 'doorbell' || device.type === 'hub' || device.type === 'main_lcd';
                return (
                  <tr key={device.device_id}>
                    <td><DeviceName device={device} /></td>
                    <td style={{ textTransform: 'capitalize' }}>{deviceKind(device)}</td>
                    <td>
                      <span className={statusChipClass(device.online, device.last_seen, device.type)}>
                        {getStatusText(device.online, device.last_seen || null, device.type)}
                      </span>
                    </td>
                    <td>
                      {battery === undefined && isMainsPowered(device) ? (
                        <span className="g-dim">Plugged in</span>
                      ) : (
                        <div className="g-row">
                          <BatteryRing
                            battery={battery}
                            online={device.online}
                            label={batteryLabel(device.name || deviceKind(device), battery, device.online)}
                          />
                          <span className={device.online && battery !== undefined ? 'g-num' : 'g-dim'}>
                            {batteryText(battery, device.online)}
                          </span>
                        </div>
                      )}
                    </td>
                    <td>{formatTimestamp(device.last_seen)}</td>
                    <td className="g-num-cell">
                      {view === 'sensors' ? (
                        <button className="g-btn g-btn--ghost" onClick={() => setSelectedSensor(device)}>Details</button>
                      ) : canOpen ? (
                        <button className="g-btn g-btn--ghost" onClick={handleDeviceClick(device)}>Open</button>
                      ) : (
                        <span className="g-dim">-</span>
                      )}
                    </td>
                  </tr>
                );
              })}
            </tbody>
          </table>
        </div>
      ) : (
        <div className="g-empty">
          <strong>No {view === 'devices' ? 'devices' : 'sensors'} found</strong>
          <p>They will appear here after the backend reports enrolled hardware.</p>
        </div>
      )}

      {sensorModal.render && shownSensor && (
        <ModalPortal>
          <div className={sensorModal.className} role="dialog" aria-modal="true" aria-labelledby="sensor-details-title" onClick={() => setSelectedSensor(null)}>
            <div className="g-pane g-modal__card" onClick={(event) => event.stopPropagation()}>
              <div className="g-modal__head">
                <div>
                  <h2 id="sensor-details-title">{shownSensor.name || 'Sensor details'}</h2>
                  <p>{shownSensor.device_id || 'N/A'} · {shownSensor.online ? 'online' : 'offline'}</p>
                </div>
                <button className="g-icon-btn" onClick={() => setSelectedSensor(null)} aria-label="Close">
                  <svg width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round">
                    <path d="M18 6 6 18M6 6l12 12" />
                  </svg>
                </button>
              </div>

              <dl className="g-info">
                <div><dt>Connection</dt><dd>{shownSensor.online ? 'Online' : 'Offline'}</dd></div>
                <div><dt>Device type</dt><dd>{shownSensor.sensor_data?.device_type || shownSensor.type || '-'}</dd></div>
                <div><dt>Last updated</dt><dd>{formatTimestamp(shownSensor.last_seen)}</dd></div>
                <div><dt>Battery</dt><dd>{shownSensor.online && getBatteryPercent(shownSensor) !== undefined ? `${getBatteryPercent(shownSensor)}%` : '-'}</dd></div>
                <div><dt>Voltage</dt><dd>{shownSensor.online && shownSensor.sensor_data?.battery_voltage ? `${shownSensor.sensor_data.battery_voltage.toFixed(2)}V` : '-'}</dd></div>
                <div><dt>Boot count</dt><dd>{shownSensor.online ? shownSensor.sensor_data?.boot_count ?? '-' : '-'}</dd></div>
                <div><dt>Forwarded by</dt><dd>{shownSensor.online ? shownSensor.sensor_data?.forwarded_by || '-' : '-'}</dd></div>
                <div><dt>Alert state</dt><dd>{shownSensor.online ? shownSensor.sensor_data?.alert ? 'Active' : 'Normal' : '-'}</dd></div>
                <div><dt>Sample count</dt><dd>{shownSensor.online ? shownSensor.sensor_data?.sample_count ?? '-' : '-'}</dd></div>
              </dl>

              <div className="g-grid g-grid--2" style={{ marginTop: 'var(--s-5)' }}>
                {shownSensor.sensor_data?.temperature !== undefined && (
                  <div className="g-tile"><p className="g-label"><Thermometer size={14} /> Temperature</p><div className="g-metric-sm g-num">{shownSensor.online ? shownSensor.sensor_data.temperature.toFixed(1) : '-'}<small>&deg;C</small></div></div>
                )}
                {shownSensor.sensor_data?.humidity !== undefined && (
                  <div className="g-tile"><p className="g-label"><Droplet size={14} /> Humidity</p><div className="g-metric-sm g-num">{shownSensor.online ? shownSensor.sensor_data.humidity.toFixed(1) : '-'}<small>%</small></div></div>
                )}
                {shownSensor.sensor_data?.gas_level !== undefined && (
                  <div className="g-tile"><p className="g-label"><Wind size={14} /> Gas</p><div className="g-metric-sm g-num">{shownSensor.online ? shownSensor.sensor_data.gas_level : '-'}<small>ppm</small></div></div>
                )}
                {shownSensor.sensor_data?.light_lux !== undefined && (
                  <div className="g-tile"><p className="g-label"><Zap size={14} /> Light</p><div className="g-metric-sm g-num">{shownSensor.online ? shownSensor.sensor_data.light_lux.toFixed(0) : '-'}<small>lux</small></div></div>
                )}
              </div>

              <div className="g-modal__foot">
                <button className="g-btn g-btn--primary" onClick={() => setSelectedSensor(null)}>Done</button>
              </div>
            </div>
          </div>
        </ModalPortal>
      )}
    </div>
  );
}

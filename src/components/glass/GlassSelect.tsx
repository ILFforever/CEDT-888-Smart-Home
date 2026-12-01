'use client';

import React, { useCallback, useEffect, useId, useRef, useState } from 'react';
import { createPortal } from 'react-dom';
import { Check, ChevronDown } from 'lucide-react';

/**
 * The app's dropdown. Use this instead of a browser <select>: the OS menu is
 * unthemed (white list in dark mode) and does not match the Glass fields.
 *
 * Same look and placement rules as StationPresetPicker (it reuses the
 * .g-preset__* styles): the menu is portalled to <body> so modals and
 * scrolling cards cannot clip it, opens above the trigger when there is no
 * room below, and is keyboard-complete - Up/Down, Home/End, typeahead,
 * Enter/Space to choose, Escape/Tab to close.
 */

export interface GlassSelectOption<T extends string = string> {
  value: T;
  label: string;
  /** Optional second line under the label. */
  hint?: string;
}

interface GlassSelectProps<T extends string> {
  value: T;
  onChange: (value: T) => void;
  options: GlassSelectOption<T>[];
  /** Id for the trigger so a <label htmlFor> points at it. */
  id?: string;
  /** Needed when no visible <label htmlFor> names the control. */
  ariaLabel?: string;
  disabled?: boolean;
  placeholder?: string;
}

const VIEWPORT_PADDING = 8;
const MENU_GAP = 6;
const MENU_MAX_HEIGHT = 320;
const MENU_MIN_WIDTH = 180;

export default function GlassSelect<T extends string>({
  value,
  onChange,
  options,
  id,
  ariaLabel,
  disabled = false,
  placeholder = 'Choose…',
}: GlassSelectProps<T>) {
  const menuId = useId();
  const [open, setOpen] = useState(false);
  const [activeIndex, setActiveIndex] = useState(0);
  const [menuStyle, setMenuStyle] = useState<React.CSSProperties | null>(null);
  const rootRef = useRef<HTMLDivElement>(null);
  const buttonRef = useRef<HTMLButtonElement>(null);
  const menuRef = useRef<HTMLDivElement>(null);
  const optionRefs = useRef<Array<HTMLButtonElement | null>>([]);
  const typeahead = useRef({ query: '', at: 0 });

  const selectedIndex = options.findIndex((option) => option.value === value);
  const selected = selectedIndex >= 0 ? options[selectedIndex] : null;

  const place = useCallback(() => {
    const button = buttonRef.current;
    if (!button) return;
    const rect = button.getBoundingClientRect();
    const width = Math.min(Math.max(rect.width, MENU_MIN_WIDTH), window.innerWidth - VIEWPORT_PADDING * 2);
    const maxHeight = Math.min(MENU_MAX_HEIGHT, window.innerHeight - VIEWPORT_PADDING * 2);
    const height = Math.min(menuRef.current?.offsetHeight ?? maxHeight, maxHeight);
    const below = window.innerHeight - rect.bottom - VIEWPORT_PADDING;
    const above = rect.top - VIEWPORT_PADDING;
    const openAbove = below < height + MENU_GAP && above > below;
    const top = openAbove ? rect.top - height - MENU_GAP : rect.bottom + MENU_GAP;
    setMenuStyle({
      left: Math.min(Math.max(VIEWPORT_PADDING, rect.left), window.innerWidth - VIEWPORT_PADDING - width),
      top: Math.min(Math.max(VIEWPORT_PADDING, top), window.innerHeight - VIEWPORT_PADDING - height),
      width,
      maxHeight,
      gridTemplateColumns: 'minmax(0, 1fr)',
      gap: 2,
    });
  }, []);

  useEffect(() => {
    if (open && disabled) setOpen(false);
  }, [open, disabled]);

  useEffect(() => {
    if (!open) return;
    const closeFromOutside = (event: PointerEvent) => {
      const target = event.target as Node;
      if (rootRef.current?.contains(target) || menuRef.current?.contains(target)) return;
      setOpen(false);
    };
    const closeFromEscape = (event: KeyboardEvent) => {
      if (event.key !== 'Escape') return;
      // Stop a surrounding modal from closing on the same key press.
      event.stopPropagation();
      setOpen(false);
      buttonRef.current?.focus();
    };
    const reposition = () => place();
    const frame = requestAnimationFrame(() => {
      place();
      optionRefs.current[activeIndex]?.focus();
    });
    document.addEventListener('pointerdown', closeFromOutside);
    document.addEventListener('keydown', closeFromEscape, true);
    document.addEventListener('scroll', reposition, true);
    window.addEventListener('resize', reposition);
    return () => {
      cancelAnimationFrame(frame);
      document.removeEventListener('pointerdown', closeFromOutside);
      document.removeEventListener('keydown', closeFromEscape, true);
      document.removeEventListener('scroll', reposition, true);
      window.removeEventListener('resize', reposition);
    };
  }, [open, activeIndex, place]);

  const openMenu = (index = selectedIndex >= 0 ? selectedIndex : 0) => {
    setActiveIndex(index);
    place();
    setOpen(true);
  };

  const choose = (index: number) => {
    onChange(options[index].value);
    setOpen(false);
    requestAnimationFrame(() => buttonRef.current?.focus());
  };

  const findByTypeahead = (key: string, from: number) => {
    const now = Date.now();
    const query = now - typeahead.current.at < 600 ? typeahead.current.query + key : key;
    typeahead.current = { query, at: now };
    const start = query.length > 1 ? from : from + 1;
    for (let step = 0; step < options.length; step += 1) {
      const candidate = (start + step) % options.length;
      if (options[candidate].label.toLowerCase().startsWith(query)) return candidate;
    }
    return -1;
  };

  const onTriggerKeyDown = (event: React.KeyboardEvent<HTMLButtonElement>) => {
    if (event.key !== 'ArrowDown' && event.key !== 'ArrowUp') return;
    event.preventDefault();
    openMenu(event.key === 'ArrowUp' ? options.length - 1 : undefined);
  };

  const onOptionKeyDown = (event: React.KeyboardEvent<HTMLButtonElement>, index: number) => {
    let next = index;
    if (event.key === 'ArrowDown') next = (index + 1) % options.length;
    else if (event.key === 'ArrowUp') next = (index - 1 + options.length) % options.length;
    else if (event.key === 'Home') next = 0;
    else if (event.key === 'End') next = options.length - 1;
    else if (event.key === 'Tab') {
      setOpen(false);
      return;
    } else if (event.key.length === 1 && event.key !== ' ' && !event.ctrlKey && !event.metaKey && !event.altKey) {
      const match = findByTypeahead(event.key.toLowerCase(), index);
      if (match < 0) return;
      next = match;
    } else return;
    event.preventDefault();
    setActiveIndex(next);
    optionRefs.current[next]?.focus();
  };

  return (
    <div className="g-preset" ref={rootRef}>
      <button
        ref={buttonRef}
        id={id}
        className="g-preset__trigger"
        type="button"
        disabled={disabled}
        aria-label={ariaLabel}
        aria-haspopup="listbox"
        aria-expanded={open}
        aria-controls={open ? menuId : undefined}
        onClick={() => (open ? setOpen(false) : openMenu())}
        onKeyDown={onTriggerKeyDown}
      >
        <span>{selected?.label ?? placeholder}</span>
        <ChevronDown size={16} aria-hidden="true" />
      </button>

      {open && menuStyle && createPortal(
        <div ref={menuRef} className="g-preset__menu" id={menuId} role="listbox" aria-label={ariaLabel} style={menuStyle}>
          {options.map((option, index) => (
            <button
              key={option.value}
              ref={(node) => { optionRefs.current[index] = node; }}
              className="g-preset__option"
              type="button"
              role="option"
              aria-selected={selectedIndex === index}
              onClick={() => choose(index)}
              onKeyDown={(event) => onOptionKeyDown(event, index)}
            >
              <span>
                {option.label}
                {option.hint && <small>{option.hint}</small>}
              </span>
              {selectedIndex === index && <Check size={15} aria-hidden="true" />}
            </button>
          ))}
        </div>,
        document.body,
      )}
    </div>
  );
}

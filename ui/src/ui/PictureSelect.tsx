import { ChevronDown } from 'lucide-react';
import { useRef, useState, type KeyboardEvent, type ReactNode } from 'react';
import { below, Menu, type Point } from './overlays';

/** The choice an arrow key moves to: the next or previous one, stopping at the ends as a native select does. */
export function steppedChoice(key: string, chosen: number, count: number): number {
  const step = key === 'ArrowDown' ? 1 : key === 'ArrowUp' ? -1 : 0;
  return Math.max(0, Math.min(count - 1, chosen + step));
}

/** A menu of choices that have both a picture and a name (filter types): the button shows the chosen one's, the menu
    every one's. A native select can't hold pictures (design-system.md, DS14). */
export function PictureSelect({
  label,
  choices,
  picture,
  value,
  onChange,
  className = '',
}: {
  /** What is chosen, for the tooltip and screen readers. */
  label: string;
  choices: string[];
  picture: (choice: string) => ReactNode;
  value: number;
  onChange: (value: number) => void;
  className?: string;
}) {
  const [at, setAt] = useState<Point | null>(null);
  const button = useRef<HTMLButtonElement>(null);
  const name = choices[value] ?? '';
  // The menu's chosen item takes the focus as it opens, so the menu can't know that it came from here.
  const close = () => {
    setAt(null);
    button.current?.focus({ preventScroll: true });
  };
  // Closed, the arrow keys go through the choices, as a native select's do.
  const onKeyDown = (e: KeyboardEvent) => {
    if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
    e.preventDefault();
    e.stopPropagation();
    const next = steppedChoice(e.key, value, choices.length);
    if (next !== value) onChange(next);
  };
  return (
    <>
      <button
        ref={button}
        type="button"
        className={`picture-select ${className}`.trim()}
        aria-haspopup="menu"
        aria-expanded={at !== null}
        aria-label={`${label}: ${name}`}
        title={`${label}: ${name}`}
        onClick={() => setAt(at === null && button.current ? below(button.current) : null)}
        onKeyDown={onKeyDown}
      >
        {picture(name)}
        <span className="picture-select-name">{name}</span>
        <ChevronDown size={12} />
      </button>
      {at && (
        <Menu at={at} onClose={close} aria-label={label}>
          {choices.map((choice, i) => (
            <button
              key={choice}
              type="button"
              role="menuitemradio"
              aria-checked={i === value}
              // The arrow keys start from the chosen one.
              autoFocus={i === value}
              className={`menu-item picture-item ${i === value ? 'chosen' : ''}`}
              onClick={() => {
                close();
                if (i !== value) onChange(i);
              }}
            >
              {picture(choice)}
              {choice}
            </button>
          ))}
        </Menu>
      )}
    </>
  );
}

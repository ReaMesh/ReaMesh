import { Folder } from "lucide-react";
import { Hint } from "@/components/Hint";
import { splitPath, tildePath } from "@/lib/format";

/** A long path in one line: the middle folds away, both ends stay readable. */
export function PathField({ path, action }: { path: string; action?: React.ReactNode }) {
  const [start, end] = splitPath(tildePath(path));
  return (
    <div className="flex h-8 min-w-0 items-center gap-2 rounded-lg bg-muted pl-2.5 pr-1">
      <Folder className="size-3.5 shrink-0 text-muted-foreground" aria-hidden="true" />
      <Hint label={path} overflowOnly>
        <span className="flex min-w-0 flex-1 text-[12px] text-foreground/80">
          {/* One path to a screen reader, not two halves. */}
          <span className="sr-only">{path}</span>
          <span className="truncate" aria-hidden="true">
            {start}
          </span>
          <span className="shrink-0 whitespace-pre" aria-hidden="true">
            {end}
          </span>
        </span>
      </Hint>
      {action}
    </div>
  );
}
